#include "myview.h"
#include <QtAlgorithms>
#include <algorithm>
#include <math.h>
#include <cmath>
#include <limits>
#include <QDebug>
#include <QPainterPath>
#include <QBitmap>
#include <QRadialGradient>
#include <QTransform>
#include <QGraphicsRotation>
#include <frame.h>
#include <QFileInfo>
#include <QMessageBox>
#include <QSpinBox>
#include <QCheckBox>
#include <animationoptions.h>
#include <QInputDialog>
#include <QMessageBox>
#include <QShortcut>
#include "shortcuts.h"
#include <QTabletEvent>
#include <QRandomGenerator>
#include <QApplication>
#include <QScrollBar>
#include <QPixmapCache>
#include "uiItems.h"
#include "framepresenter.h"
#include "layeroptions.h" // BoxBlur(), InterpolateLayerOptions()


bool    is_right_pressed = false;
bool    is_middle_pressed = false;
bool    is_pressed = false;
extern float zoom_lvl;
QPointF starting_coord; //mouse click coordinateBuffer
QPointF coord; //current mouse pos
float   length_buffer;
float zoom_lvl_buf;
FrameData* stick_library_buffer; ///< current library: data only since Phase 2b
extern QSpinBox * onion_skin_sb;
// start_stick_figure_rotation/start_stick_figure_scale became static members of
// StickFigure (the class that consumes them) — see StickFigure.h
bool translate_scene = false;
bool rotate_scene = false;
bool scale_scene = false;
StickFigure* join_to_stick_figure;
StickFigure* split_to_stick_figure;;
StickData* join_to_stick;
StickData* split_to_stick;
extern QString image_name_buffer;
extern qint32 W;
extern qint32 H;
extern QGraphicsRectItem* my_rect;
extern QGraphicsRectItem* limit_rect;
// play_back is a MyView member now (see myview.h);
// load_file: removed — it was only written (mymainwindow.cpp) and never read by anyone
extern QImage * image_draw_buffer ;
extern int auto_save_interval;
extern int handle_size;

#define MAXUNDO 50 ///< cap on undo_stack depth, enforced via QUndoStack::setUndoLimit()
#define MAXDRAWUNDO 20 ///< cap on draw mode's own stroke history (PushDrawUndo()); shallower
                       ///< than MAXUNDO because an entry holds layer pixels: the active layer
                       ///< cropped to its painted box (CropFreehandLayer()), or the previous
                       ///< entry's cut reused when the canvas did not change

/**
 * @details Builds the first, empty document the rest of the app edits (NewDocument(): a fresh
 * Animation and its undo stack) and the default gray pen/brush new sticks inherit. The first
 * frame is added by the caller (Widget's constructor), as for every new document.
 */
MyView::MyView(QWidget *parent) : QGraphicsView(parent)
{
    ActivateFirst(NewDocument());
    setMouseTracking(true);
    my_pen.setWidth(10);
    my_brush.setStyle(Qt::SolidPattern);
    my_brush.setColor(Qt::gray);
    my_pen.setCapStyle(Qt::RoundCap);
    stick_library_buffer = new FrameData();
    // Undo and Redo (Ctrl+Z / Ctrl+Y unless changed in the Settings, see shortcuts.h):
    // window-scoped shortcuts so undo/redo work from the keyboard regardless of which
    // canvas child has focus, same targets as the undo/redo toolbar buttons (widget.cpp).
    // In draw mode they drive the session-local image undo chain instead of undo_stack —
    // the shortcut consumes the key before keyPressEvent sees it, so the dispatch lives here.
    QShortcut *undo_key = new QShortcut(this), *redo_key = new QShortcut(this);
    BindShortcut(SC_UNDO, undo_key);
    BindShortcut(SC_REDO, redo_key);
    connect(undo_key, &QShortcut::activated, this, [this]{ Undo(); });
    connect(redo_key, &QShortcut::activated, this, [this]{ Redo(); });
    draw_brush_stamp = MakeRoundBrush(128, draw_brush_hardness, draw_brush_roundness); // built-in round tip
    // the item cache of heavy sticks (StickGraphicsItem::SyncCacheMode()) lives in QPixmapCache,
    // whose 10 MiB default holds about one canvas-sized stick
    QPixmapCache::setCacheLimit(qMax(QPixmapCache::cacheLimit(), 64 * 1024));
}

/**
 * @details Destruction order matters: handles first (they live on the scene and are
 * read while a StickGraphicsItem is torn down), then every document — this is the sole owner
 * of the frames, since Animation has no destructor that frees them, so there is no double free.
 * The active document goes the parked documents' way: its frame rows are still in the list
 * widget, and deleting a QListWidgetItem takes it out of its list. The library buffer is deleted
 * here because it is created in the constructor; copy_stick_figure_buffer is the (possibly null)
 * paste buffer.
 */
MyView::~MyView()
{
    if (my_animation->current_frame != nullptr) // a view that was never given a frame has nothing to detach
    {
        for (StickFigure* S : my_animation->CurrentFrame()->stick_figures)
        {
            RemoveHandles(S);
        }
    }
    active_document = nullptr; // DestroyDocument() frees parked documents only
    while(!documents.isEmpty())
        DestroyDocument(documents.last());
    delete copy_stick_figure_buffer;
    delete stick_copy_buffer; // "Copy sticks" buffer, possibly null
    qDeleteAll(multi_copy_buffer); // multi-selection copy buffer: pure data
    // created in the constructor, so freed here: without this the current library
    // stays allocated until the process ends
    delete stick_library_buffer;
}

/**
 * @details The stack's indexChanged is wired here once, capturing the document: an edit, undo or
 * redo raises the document's op_count (unsaved work, autosave cadence) and, since only the active
 * stack is ever pushed or undone, edit_serial (the current frame changed, MarkFrameEdited() at
 * frame leave) and the vector Transform box repaint (it is drawn in the foreground, outside any
 * item's rect). UndoIndexChanged() relays it to the widgets. Autosave fires every
 * auto_save_interval operations once the document has a file; indexChanged fires on undo/redo
 * too, which are edits worth saving.
 */
AnimationDocument *MyView::NewDocument()
{
    AnimationDocument *doc = new AnimationDocument;
    doc->animation = new Animation();
    doc->animation->scene = scene(); // null for the constructor's document: Widget sets it with the scene
    doc->animation->width = W;       // a new animation starts at the current canvas size
    doc->animation->height = H;
    doc->undo = new QUndoStack();
    doc->undo->setUndoLimit(MAXUNDO);
    connect(doc->undo, &QUndoStack::indexChanged, this, [this, doc](int index){
        edit_serial++;
        if(vector_tool == VT_TRANSFORM && viewport())
            viewport()->update();
        doc->op_count++;
        if(doc == active_document && QFile::exists(doc->path) && doc->op_count % auto_save_interval == 0)
            emit AutoSaveTrigger();
        emit UndoIndexChanged(index);
    });
    documents.append(doc);
    return doc;
}

/// @details No leave step: there is nothing on screen yet.
void MyView::ActivateFirst(AnimationDocument *doc)
{
    active_document = doc;
    my_animation = doc->animation;
    undo_stack = doc->undo;
}

/// @details my_rect stays in the scene: only its rectangle and the scene rect follow the canvas.
void MyView::ApplyCanvasSize()
{
    my_rect->setRect(0, 0, W, H);
    limit_rect->setRect(-my_rect->rect().width()/10, -my_rect->rect().height()/10,
                        my_rect->rect().width()*1.1, my_rect->rect().height()*1.1);
    scene()->setSceneRect(limit_rect->rect());
}

/**
 * @details Three phases, in this order:
 * 1. LEAVE, while the outgoing document is still active: ending a draw, vector, polygon or IK
 *    session, or cancelling a half-drawn stick, may push an undo step or trigger an autosave, and
 *    both must reach that document. Not ChangeTool(): it also frees image_draw_buffer while `tool`
 *    stays DRAWIMG, whose next click reads it. LeaveFrame() then takes the frame off the canvas.
 * 2. PARK what lives in app-wide state: the frame rows (taken, not deleted: the frames keep their
 *    linked_item), the canvas size (globals W/H) and the view navigation. Then free what a
 *    hidden animation does not need, back to the state a file load leaves: every stick view
 *    (~2 KB a stick, kept by every visited frame) and the onion ghosts (a cache, up to a
 *    canvas-sized pixmap each).
 * 3. ENTER the incoming document: swap the pointers, give back its globals, rows and view, put
 *    the panels back on its type (UpdateTab(): tab_type is per Animation, the panels are shared),
 *    then EnterFrame() on its current frame. A document without frames (just created, the caller
 *    adds one) enters nothing.
 */
void MyView::ActivateDocument(AnimationDocument *doc)
{
    if(doc == active_document)
        return;
    // ---- 1. leave ----
    if(draw_mode)
        ExitDrawMode();
    ExitVectorMode();
    DeselectAllVertices();
    if(poly_session_active)
        FinishPolygonSession();
    if(ik_drawing)
        CancelIkDrawing();
    if(my_animation->current_frame != nullptr && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
            && my_animation->CurrentFrame()->CurrentStickFigure()->draw_count == 1)
        my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
    LeaveFrame();
    // ---- 2. park ----
    AnimationDocument *old_doc = active_document;
    while(my_frame_widget_list->count() > 0)
        old_doc->frame_rows.append(my_frame_widget_list->takeItem(0));
    // the parked animation goes back to the state a file load leaves: no views and no onion
    // ghosts (EnterFrame() builds both again for the frame shown on return)
    for(Frame *f : old_doc->animation->frame_list){
        for(StickFigure *S : f->stick_figures)
            for(StickData *s : S->stick_list)
                FramePresenter::DetachView(s, scene());
        f->onion_pixmap = QPixmap();
        f->onion_dirty = true;
    }
    // the ghost items share those pixmaps: an incoming tab without frames enters no frame, so
    // UpdateOnionSkins() would not clear them from the canvas
    qDeleteAll(onion_skins);
    onion_skins.clear();
    old_doc->animation->width = W;
    old_doc->animation->height = H;
    old_doc->view_xf = transform();
    old_doc->view_centre = mapToScene(viewport()->rect().center());
    old_doc->zoom = zoom_lvl;
    old_doc->has_view = true;
    // ---- 3. enter ----
    active_document = doc;
    my_animation = doc->animation;
    undo_stack = doc->undo;
    W = my_animation->width;
    H = my_animation->height;
    ApplyCanvasSize();
    for(QListWidgetItem *row : doc->frame_rows)
        my_frame_widget_list->addItem(row);
    doc->frame_rows.clear();
    if(doc->has_view){
        setSceneRect(QRectF()); // drop the room UnlockViewNavigation() made around the other canvas
        setTransform(doc->view_xf);
        zoom_lvl = doc->zoom;
        centerOn(doc->view_centre);
    }
    else
        ResetView();
    my_animation->UpdateTab(my_animation->TabType());
    if(my_animation->current_frame != nullptr && !my_animation->frame_list.isEmpty())
        EnterFrame(my_animation->current_frame);
    emit UndoIndexChanged(undo_stack->index());
}

/**
 * @details Frees in dependency order: the parked frame rows (each frame's linked_item, owned by
 * the document while parked), the frames (~Frame -> ~StickFigure detaches and deletes the views
 * and the layer group), the animation, then the undo stack, whose commands free their snapshots.
 * The stack is disconnected first: its destructor clear()s it, which emits indexChanged, and the
 * lambda wired in NewDocument() would write into the freed document.
 */
void MyView::DestroyDocument(AnimationDocument *doc)
{
    Q_ASSERT(doc != active_document);
    for(Frame *f : doc->animation->frame_list){
        delete f->linked_item; // a parked row, or (from ~MyView) one still in the list: it leaves it
        delete f;
    }
    delete doc->animation;
    disconnect(doc->undo, nullptr, this, nullptr);
    delete doc->undo;
    documents.removeOne(doc);
    delete doc;
}

/**
 * @details ChangeTool() runs first so the tool being left cleans up (e.g. a half-drawn
 * stick is cancelled) before `tool` flips to the new id. Called by the toolbar button
 * slots in widget.cpp.
 */
void MyView::SetTool(int new_tool)
{
    // choosing ANY tool leaves draw mode: brush/eraser are sub-tools of the
    // draw panel (they don't go through SetTool), so every SetTool is a "non-draw" tool.
    // Here because draw mode may have been started with the tool still on NOTOOL (a draw
    // panel tool or layer edit), a case the DRAWFREEHAND branch of ChangeTool() would not cover
    if(draw_mode)
        ExitDrawMode();

    ChangeTool();

    tool = new_tool;
    // the handle/bounding box appear on the selection tools and vanish on the others (spec).
    // do NOT re-centre the pivot: a tool change must keep the position of the handle
    // the user moved with Ctrl-drag (a NEW selection re-centres it by itself, via
    // UpdateMultiSelectionUI(true)). Before, switching to ROTATE/SCALE put it back at the centre.
    UpdateSelectionDecorations(false);
}

/**
 * @details resetTransform() drops zoom and rotation at once; clearing the view's own scene
 * rect makes it follow the scene's again, which is what removes the room
 * UnlockViewNavigation() made for panning. Centring on the canvas is the un-panned state,
 * the same one the Widget constructor starts from.
 */
void MyView::ResetView()
{
    resetTransform();
    zoom_lvl = 1.0;
    setSceneRect(QRectF());
    centerOn(my_rect->sceneBoundingRect().center());
}

/// @details Read back from the transform rather than tracked, so zoom changes (which scale
/// m11/m12 alike) and ResetView() need no bookkeeping.
qreal MyView::ViewAngle() const
{
    return atan2(transform().m12(), transform().m11()) * 180.0 / M_PI;
}

/// @details sqrt(|det|): a rotation leaves the determinant alone, so this is the zoom at any angle.
qreal MyView::ViewZoom() const
{
    return sqrt(qAbs(transform().determinant()));
}

/// @details r is two diagonals of the visible area: one drag can't move the mouse much
/// farther than a screen, and a pan past it just stops at the scroll limit until the next
/// press re-centres the room. The scene's rect stays inside, so the scroll bars still
/// reach the whole canvas.
void MyView::UnlockViewNavigation()
{
    QRectF visible = mapToScene(viewport()->rect()).boundingRect();
    QPointF centre = visible.center();
    qreal r = 2 * QLineF(visible.topLeft(), visible.bottomRight()).length();
    // ponytail: a canvas resize/load while panned leaves this rect on the old canvas until
    // the next PANVIEW/ROTATEVIEW press or ResetView(); hook sceneRectChanged if it shows
    setSceneRect(scene()->sceneRect().united(QRectF(centre.x() - r, centre.y() - r, 2*r, 2*r)));
    centerOn(centre);
}

/// @details Angle of `p` around `centre`, clockwise on screen like rotate().
static qreal AngleAround(QPoint centre, QPoint p)
{
    QPoint d = p - centre;
    return atan2(d.y(), d.x()) * 180.0 / M_PI;
}

/// @details QGraphicsView turns and scales about the viewport centre (its anchor), so the
/// canvas is put back afterwards by scrolling. The target is the spot latched at the press,
/// NOT the previous step's position: re-reading a rounded position every step (as the first
/// cut did through centerOn(), which truncates) walked the canvas off by ~half a pixel per
/// mouse event. Unlocking before AND after: before, so Qt has nothing to re-centre mid-step;
/// after, so the scroll has room at the new zoom.
void MyView::TurnAndZoomView(qreal degrees, qreal factor)
{
    UnlockViewNavigation();
    rotate(degrees);
    scale(factor, factor);
    UnlockViewNavigation();
    QPoint drift = mapFromScene(my_rect->sceneBoundingRect().center()) - view_pivot_screen;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + drift.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() + drift.y());
}

/**
 * @details Removes the currently selected figure layer from the frame, its list-widget
 * row and the flattened total_sticks z-order list, then hands selection to a surviving
 * layer (Animation::UpdateSelection()) — without that the list's currentRow could stay
 * on Qt's default post-takeItem row and a following Move-Layer would move the wrong one.
 * Refuses to remove the last layer. Also reached from keyPressEvent() (Delete on a
 * master stick) and from the JOIN tool once two figures have been merged.
 */
void MyView::DeleteStickFigure()
{
    bool update_current_stick_figure =  false;
    if(my_stick_figure_widget_list->selectedItems().count() == 1 && my_animation->current_frame->stick_figures.count()>1)
    {
        //pick the stickfigure selected in the graphical list
        QListWidgetItem *current = my_stick_figure_widget_list->selectedItems()[0];
        // extract the user data stored in it, a pointer to a stickfigure
        QVariant  retrieved_data = (current->data(Qt::UserRole));
        //convert the data back
        StickFigure* cs = qvariant_cast<StickFigure*>(retrieved_data);
        update_current_stick_figure = (cs == my_animation->CurrentFrame()->CurrentStickFigure());

        //destroy the list item
        my_stick_figure_widget_list->takeItem(my_stick_figure_widget_list->row(current));
        delete current;
        // delete from the total list
        for(StickData*s:cs->stick_list){
            my_animation->CurrentFrame()->total_sticks.removeAll(s);
        }
        //remove it from the frame and destroy it
        StickFigure* ns = my_animation->current_frame->RemoveStickFigure(cs);
        // Now check that the new selection is not null and update the selection
        // of the widget list
        if(ns!=NULL && ns!=nullptr)
        {
            my_animation->UpdateSelection(ns);
            my_stick_figure_widget_list->clearSelection();
            ns->linked_item->setSelected(true);
            // without this, currentRow() could stay on the row Qt selects by default after
            // takeItem() instead of on ns's: a following Move Layer Up/Down would then have
            // moved a different row from the one the Z is applied to (my_animation->CurrentFrame()->CurrentStickFigure())
            my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(ns->linked_item));
        }
        my_animation->current_frame->UpdateIcon();
        if(update_current_stick_figure){
             ArrowSelection();
        }
    }
    else{
        QMessageBox::about(this,"error","There must be at least one stickfigure layer in the scene");
    }

}
//change the depth order of the selected stickfigure
/**
 * @details Keeps two things in step: the model z-order (Frame::StickfigureToTop/
 * ToBottom/AboveBelow(), which restack the sticks) and the layer list widget (the
 * row is physically moved with takeItem()/insertItem()). Driven by the move-layer
 * buttons in widget.cpp; `mode` picks top/bottom/one-step and `increment` gives the
 * step direction for the one-step case.
 */
void MyView::MoveStickFigureZ(int increment, int mode)
{
    if(draw_mode)
        ExitDrawMode(); // reordering the layers closes the drawing session
    ExitVectorMode();
    if(my_stick_figure_widget_list->count() <= 1 )
        return;
    // multi-selection: apply the move to every selected figure, in an order that keeps their
    // relative positions. Rows: UP moves towards row 0, DOWN towards the last row, TOP sends a
    // figure to the last row, BOTTOM to row 0.
    // - one step (UP/DOWN): the figure nearest the destination moves first, so it never lands on a
    //   selected figure that has not moved yet;
    // - all the way (TOP/BOTTOM): the figure farthest from the destination moves first, because the
    //   last one sent ends nearest the edge.
    // So UP and TOP go in ascending rows, DOWN and BOTTOM in descending rows.
    static bool multi_reentry = false; // only one gesture exists at a time, like the other static latches
    if(MultiSelectionActive() && !multi_reentry){
        multi_reentry = true;
        QList<StickFigure*> ordered = multi_selection;
        std::sort(ordered.begin(), ordered.end(), [this](StickFigure *a, StickFigure *b){
            return my_stick_figure_widget_list->row(a->linked_item)
                 < my_stick_figure_widget_list->row(b->linked_item);
        });
        if(mode == MODE_DOWN || mode == MODE_BOTTOM)
            std::reverse(ordered.begin(), ordered.end());
        // one step: selected figures already packed against the destination edge cannot move,
        // and the next one must not step past them
        int edge = mode == MODE_UP ? 0 : my_stick_figure_widget_list->count() - 1;
        for(StickFigure *S : ordered){
            if(!my_animation->current_frame->stick_figures.contains(S) || !S->linked_item)
                continue;
            const int row = my_stick_figure_widget_list->row(S->linked_item);
            if((mode == MODE_UP || mode == MODE_DOWN) && row == edge){
                edge += mode == MODE_UP ? 1 : -1;
                continue;
            }
            my_stick_figure_widget_list->setCurrentRow(row);
            my_animation->UpdateSelection(S);
            MoveStickFigureZ(increment, mode);
        }
        multi_reentry = false;
        UpdateMultiSelectionUI(); // restores the selected rows in the layer list
        return;
    }
    int current_index = my_stick_figure_widget_list->currentRow();
    if(current_index < 0) // no row selected: item(new_idx) below would return nullptr
        return;
    if((current_index == 0 && increment<0)||(current_index == my_stick_figure_widget_list->count()-1 && increment>0))
        return;
    if(mode == MODE_TOP){
        increment = my_stick_figure_widget_list->count()-1-current_index;
        if(increment == 0 )
            return;
    }
    else if(mode == MODE_BOTTOM){
        increment = -current_index;
        if(increment == 0)
            return;
    }
    int new_idx = current_index+increment;
    QListWidgetItem *stick_figure_at_new_idx_item = my_stick_figure_widget_list->item(new_idx);
    // extract the user data stored in it, a pointer to a stickfigure
    QVariant  retrieved_data = (stick_figure_at_new_idx_item->data(Qt::UserRole));
    //convert the data back
    StickFigure* stick_figure_at_new_idx = qvariant_cast<StickFigure*>(retrieved_data);

    if(new_idx<my_stick_figure_widget_list->count() && new_idx>=0 && new_idx != current_index){
        if(mode == MODE_TOP){

            my_animation->CurrentFrame()->StickfigureToTop(my_animation->CurrentFrame()->CurrentStickFigure());
        }
        else if(mode == MODE_BOTTOM){
            my_animation->CurrentFrame()->StickfigureToBottom(my_animation->CurrentFrame()->CurrentStickFigure());

        }
        else if(increment>0){

            my_animation->CurrentFrame()->StickfigureAboveBelow(my_animation->CurrentFrame()->CurrentStickFigure(),stick_figure_at_new_idx,1);
        }
        else{
            my_animation->CurrentFrame()->StickfigureAboveBelow(my_animation->CurrentFrame()->CurrentStickFigure(),stick_figure_at_new_idx,0);

        }
        //move the stickfigure's layer in the graphical list
        QListWidgetItem * item = my_stick_figure_widget_list->takeItem(current_index);
        my_stick_figure_widget_list->insertItem(new_idx,item);
        item->setSelected(true);
        my_stick_figure_widget_list->setCurrentRow(new_idx);

        my_animation->current_frame->UpdateIcon();
        my_animation->CurrentFrame()->Refresh(0);
    }
}
/**
 * @details Clamps an edit position to the canvas (my_rect) plus a 10% margin on each
 * side, so a drag can't fling a stick arbitrarily far off the page. Every mouse handler
 * runs the cursor through here first; it also refreshes the global `coord` used by
 * ArrowSelection() and the tool handlers.
 */
void MyView::MapMyCoords(QPointF& my_coord, QPointF starting_point){
    coord = mapToScene(starting_point.x(),starting_point.y());
    if(my_coord.x()<-my_rect->rect().width()/10)
        my_coord.setX(-my_rect->rect().width()/10);
    if(my_coord.y()<-my_rect->rect().height()/10)
        my_coord.setY(-my_rect->rect().height()/10);
    if(my_coord.y()>my_rect->rect().height()+my_rect->rect().height()/10)
        my_coord.setY(my_rect->rect().height()+my_rect->rect().height()/10);
    if(my_coord.x()>my_rect->rect().width()+my_rect->rect().width()/10)
        my_coord.setX(my_rect->rect().width()+my_rect->rect().width()/10);
}
/**
 * @details Start of every gesture: records which button is down, maps the click to
 * scene coordinates (into `coord`/`starting_coord`) and, for a left click, branches on
 * the active `tool`. Most branches call StoreUndo() up front (the gesture may span many
 * mouseMoveEvent() calls, so the snapshot is taken once at the start) and cache each
 * stick's angle/length/scale in its view's *_buffer fields, the reference the drag
 * deltas in mouseMoveEvent() are applied against. Right/middle buttons are left for
 * pan/zoom, also handled in mouseMoveEvent().
 */
void MyView::mousePressEvent(QMouseEvent *event)
{
    if(event->button()==Qt::LeftButton){
        is_pressed = true;
    }
    else if(event->button()==Qt::RightButton){
        is_right_pressed = true;
    }else if(event->button()==Qt::MiddleButton){
        is_middle_pressed = true;
    }
    // convert the mouse coordinates to scene coordinates
    MapMyCoords(coord,event->pos());


    starting_coord   = coord; // reference for a drag with the button held
    // draw mode intercepts every input ahead of the tool: a left click starts a stroke (with a
    // snapshot for the session undo), the right/middle buttons are ignored (pan/zoom are off
    // while drawing)
    if(draw_mode){
        if(event->button()==Qt::LeftButton){
            // rectangle/ellipse: the box is starting_coord..coord, stamped at release
            draw_shaping = (draw_tool == DT_RECT || draw_tool == DT_ELLIPSE);
            if(draw_tool == DT_SEL_RECT || draw_tool == DT_SEL_LASSO || draw_tool == DT_SEL_POLY || draw_tool == DT_TRANSFORM){
                DrawSelPress(coord, event->modifiers());
            } else if(draw_tool == DT_FILL){
                BucketFill(coord); // one click, no stroke: move/release have nothing to do
            } else if(draw_tool == DT_WAND){
                MagicWandSelect(coord, event->modifiers()); // one click, like the bucket
            } else if(draw_shaping){
                if(viewport()) viewport()->update(); // the preview is drawn in drawForeground()
            } else if(IsHeld(HK_BRUSH_SIZE, event->modifiers()) || IsHeld(HK_BRUSH_OPACITY, event->modifiers())){
                // Ctrl+drag: the brush size, Alt+drag: its opacity; no stroke
                draw_adjusting = IsHeld(HK_BRUSH_SIZE, event->modifiers()) ? ADJUST_SIZE : ADJUST_OPACITY;
                draw_adjust_press_x = event->pos().x();
                draw_adjust_start = draw_adjusting == ADJUST_SIZE ? draw_brush_size : draw_brush_opacity;
                if(draw_pressure_val != 1.0)
                    draw_pressure_val = 0.5; // a pen: show what a normal press paints
                UpdateOverlay();
            } else {
                draw_stroking = true;
                draw_last_pos = coord;
                draw_smudge_carry = QImage(); // the smudge picks its paint up at the first dab
                draw_tone_source = QImage();
                draw_tone_mask = QImage();
                if((draw_tool == DT_BURN || draw_tool == DT_DODGE) && draw_canvas){
                    // the tone tools apply the curve to the press-time canvas, once per stroke
                    draw_tone_source = draw_canvas->convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    draw_tone_mask = QImage(draw_canvas->size(), QImage::Format_Grayscale8);
                    draw_tone_mask.fill(0);
                }
                if(draw_tool == DT_MAGNET && draw_canvas){
                    // the magnet grabs the canvas as it is now; each move re-warps it by the whole drag
                    draw_magnet_source = draw_canvas->convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    draw_magnet_press = draw_disp_inv.map(coord) + QPointF(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
                    draw_magnet_radius = draw_brush_size * (draw_pressure_size ? PressureFactor() : 1.0) / 2.0;
                    draw_magnet_dirty = QRect();
                } else
                    PaintStrokeSegment(coord, coord); // first dab (a single click = one dot)
                // the undo snapshot is taken at RELEASE, when the stroke is complete
            }
        }
        return;
    }
    // the vector tools (and Ctrl on a vector stick) come before the canvas tool, like draw mode
    if(VectorMousePress(event))
        return;
    if(!is_right_pressed && !is_middle_pressed){
    switch(tool)
    {
            case CLAMP:
            case NOTOOL:
            case DISPLACE:
            {
                // DISPLACE: its own two handles come first, they are what the tool is for
                if(tool == DISPLACE && event->modifiers() == Qt::NoModifier){
                    const int handle = HitDisplaceHandle(coord);
                    if(handle != 0){
                        BeginDisplace(handle);
                        break;
                    }
                }
                // Ctrl: select a polygon's vertices (Shift = multi-selection; the drag that
                // follows moves every selected vertex). These comments name the default keys
                if(IsHeld(HK_EDIT_POINTS, event->modifiers())){
                    int vertex_idx = -1;
                    StickData *hit = FindPolygonVertex(coord, &vertex_idx);
                    if(hit != nullptr){
                        if(IsHeld(HK_ADD, event->modifiers())){
                            // Shift: add the vertex to the selection, or take it out
                            if(hit->view->selected_vertices.contains(vertex_idx))
                                hit->view->selected_vertices.remove(vertex_idx);
                            else
                                hit->view->selected_vertices.insert(vertex_idx);
                        }
                        else if(!hit->view->selected_vertices.contains(vertex_idx)){
                            // click on an unselected vertex: single selection
                            DeselectAllVertices();
                            hit->view->selected_vertices.insert(vertex_idx);
                        }
                        // (a click without Shift on a vertex already selected leaves the
                        // selection as it is, so a multi-selection can be dragged)
                        my_animation->UpdateSelection(hit);
                        StoreUndo(); // the drag that may follow is one single edit
                        poly_vertex_drag = true;
                        hit->view->Refresh(0);
                    }
                    else{
                        // Ctrl+click on nothing: deselect everything (Shift and Alt, which add
                        // and take out, keep the selection)
                        if(!IsHeld(HK_ADD, event->modifiers()) && !IsHeld(HK_REMOVE, event->modifiers()))
                            DeselectAllVertices();
                        // Ctrl+click/drag on the empty canvas moves the selection's pivot to the
                        // cursor (replaces the old Space, spec). Not under DISPLACE, which shows
                        // no pivot: it would move it invisibly
                        if(HasActiveSelection() && tool != DISPLACE){
                            multi_pivot = coord;
                            pivot_dragging = true;
                            // single figure: record the persistent offset right away, otherwise
                            // UpdateSelectionDecorations would recompute the pivot from the old
                            // offset and the handle would bounce until the first move (bug 2)
                            if(!MultiSelectionActive()){
                                QList<StickFigure*> sel = SelectedFigures();
                                StickFigure *S = sel.isEmpty() ? nullptr : sel.first();
                                if(S != nullptr && S->master_stick != nullptr)
                                    S->pivot_offset = coord - S->master_stick->my_line.p1();
                            }
                            UpdateSelectionDecorations();
                        }
                    }
                    break;
                }
                DeselectAllVertices(); // a plain click elsewhere: the vertex selection lapses
                // ---- multi-selection of stickfigures ----
                {
                    // click (no modifiers) on the handle: drags the transforms' PIVOT, not the
                    // selection
                    if(MultiSelectionActive() && event->modifiers() == Qt::NoModifier
                            && QLineF(coord, multi_pivot).length() <= handle_size * 1.5f){
                        pivot_dragging = true;
                        break;
                    }
                    // transformation box handles: knob = rotate, corners/sides = (uniform)
                    // scale, about the movable handle. Only without modifiers (Shift/Alt stay
                    // add/remove for the selection). Must come BEFORE FigureAtPoint: the handles
                    // sit on the box's edge, not on a stick, so otherwise the rubber band would start.
                    if(SelectionHandlesActive() && event->modifiers() == Qt::NoModifier){
                        int bh = HitSelectionHandle(coord);
                        if(bh == 8){ BeginSelectionRotate(); sel_box_gesture = 2; break; }
                        if(bh >= 0){ BeginSelectionScale();  sel_box_gesture = 1; break; }
                    }
                    // texture arrows: the LOWEST priority (spec), so after the box handles;
                    // HitTextureArrow() also gives way on a stick handle by itself, so the normal
                    // rotation stays untouched
                    if(event->modifiers() == Qt::NoModifier){
                        if(TextureArrowPress(coord))
                            break;
                    }
                    StickFigure *hit_figure = FigureAtPoint(coord);
                    if(IsHeld(HK_ADD, event->modifiers()) && hit_figure != nullptr){
                        AddToMultiSelection(hit_figure); // Shift+click: add to the selection
                        break;
                    }
                    if(IsHeld(HK_REMOVE, event->modifiers()) && hit_figure != nullptr
                            && multi_selection.contains(hit_figure)){
                        RemoveFromMultiSelection(hit_figure); // Alt+click: remove from the selection
                        break;
                    }
                    if(hit_figure == nullptr){
                        // click on the empty canvas: the multi-selection lapses and the rubber
                        // band starts. Its shape (rectangle or lasso) follows the menu's check box
                        // (stickfig_lasso); the lasso is drawn in drawForeground.
                        ClearMultiSelection();
                        if(stickfig_lasso){
                            band_is_lasso = true;
                            band_poly.clear();
                            band_poly << coord;
                        } else {
                            band_is_lasso = false;
                            selection_band = new QGraphicsRectItem(QRectF(coord, coord));
                            QPen band_pen(QColor(200, 200, 200), 0);
                            band_pen.setStyle(Qt::DotLine);
                            selection_band->setPen(band_pen);
                            selection_band->setBrush(Qt::NoBrush);
                            selection_band->setZValue(199);
                            scene()->addItem(selection_band);
                        }
                        band_dragging = true;
                        break;
                    }
                    // dragging a selected figure moves the WHOLE selection; under DISPLACE a
                    // press on a figure always picks one stick to displace instead
                    if(tool != DISPLACE && MultiSelectionActive() && multi_selection.contains(hit_figure)){
                        StoreUndo();
                        multi_dragging = true;
                        break;
                    }
                    if(MultiSelectionActive())
                        ClearMultiSelection(); // click on a figure outside the selection
                }
                if(tool == DISPLACE){
                    // pick the stick; the drag that may follow moves its drawn shape
                    ArrowSelection();
                    BeginDisplace(1);
                    UpdateSelectionDecorations(true); // nothing to show here, but repaints the handles
                    break;
                }
                StoreUndo();
                // select/move and clamp prefer an unfrozen handle: a frozen one wins only when
                // it is more than one handle size closer
                ArrowSelection(PolyPickRadius());
                StickFigure::start_stick_figure_rotation = true;
                // after an undo/redo restore the current stickfigure can be null (ArrowSelection
                // returns early on an empty frame without setting it)
                if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
                    for(StickData*s:my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
                        if(s->view) s->view->angle_buffer2 = s->my_line.angle();
                    }
                }
                // single selection: handle (on the master) + bounding box (spec)
                UpdateSelectionDecorations(true);
                break;
            }
            case DRAW:
            case DRAWCIRCLE:
            case DRAWRECT:
            case DRAWTRAPEZOID:
            case DRAWTAPER:
            case DRAWIMG:
            case DRAWFREEHAND:
            case DRAWTEXT:
            case DRAWVECTOR:
            {
                DrawCmd(&coord,(int)tool);
                break;
            }
            case(ROTATE):
            {
                BeginSelectionRotate(); // snapshot + buffer (shared with the transformation box knob)
                break;
            }
            case(SCALE):
            {
                BeginSelectionScale(); // snapshot + buffer (shared with the transformation box handles)
                break;
            }
            case(MOVESCENE):
            {
                StoreUndo();
                break;
            }
            // view-only tools: no StoreUndo, the document doesn't change
            case(PANVIEW):
            {
                UnlockViewNavigation();
                view_drag_last = event->pos();
                break;
            }
            case(ROTATEVIEW):
            case(ZOOMVIEW):
            {
                // pivot = centre of the canvas, held at the screen point where it is now
                UnlockViewNavigation();
                view_pivot_screen = mapFromScene(my_rect->sceneBoundingRect().center());
                view_rotate_offset = ViewAngle() - AngleAround(view_pivot_screen, event->pos());
                view_drag_last = event->pos();
                view_zoom_start = ViewZoom();
                break;
            }
            case(ROTATESCENE):
            {
                StoreUndo();
                for(StickFigure* S: my_animation->current_frame->stick_figures){
                    //check it is not an empty layer
                    if(S->master_stick && S->stick_list.count()>0){
                        S->origin_pos_buffer = S->master_stick->my_line.p1();
                        S->scene_rotation_buffer = 0;
                        for(StickData*s:S->stick_list){
                            if(s->view) s->view->angle_buffer2 = s->my_line.angle();
                        }
                    }
                }
                break;
            }
            case(SCALESCENE):
            {
                for(StickFigure* S: my_animation->current_frame->stick_figures){
                    //check it is not an empty layer
                    if(S->master_stick && S->stick_list.count()>0){
                        S->origin_pos_buffer = S->master_stick->my_line.p1();
                        for(StickData*s:S->stick_list){
                            if(s->view){
                                s->view->scale_buffer = s->my_line.length();
                                s->view->width_buffer = s->pen.width();
                            }
                        }
                    }
                }
                StoreUndo();
                break;
            }
            case(JOIN):{
                if(my_animation->CurrentFrame()->CurrentStickFigure()!= nullptr){
                    //check layer is not empty
                    if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()>0){
                        join_to_stick_figure = my_animation->CurrentFrame()->CurrentStickFigure();
                        join_to_stick = join_to_stick_figure->current_stick;
                        StoreUndo();
                        ArrowSelection();

                        if(my_animation->CurrentFrame()->CurrentStickFigure()!=join_to_stick_figure && my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()>0){
                            RemoveHandles(join_to_stick_figure);
                            MergeStickFigures(join_to_stick_figure,join_to_stick,my_animation->CurrentFrame()->CurrentStickFigure());
                            AddHandles(join_to_stick_figure);
                            DeleteStickFigure();
                            for(StickData*s:my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
                                if(!my_animation->CurrentFrame()->total_sticks.contains(s))
                                    my_animation->CurrentFrame()->total_sticks.append(s);
                            }
                            qDebug("merge ok\r\n");
                        }
                    }
                }
                break;
            }
            case(SPLIT):{

                break;
            }
            case(FREEZE):
            case(UNFREEZE):
            {
                // only a click on a figure: ArrowSelection() alone would pick the nearest stick
                // from anywhere on the canvas
                if(FigureAtPoint(coord) == nullptr)
                    break;
                ArrowSelection();
                Frame *frame = my_animation->CurrentFrame();
                if(frame->CurrentStickFigure() == nullptr || frame->CurrentStick() == nullptr)
                    break;
                StickData *stick = frame->CurrentStick();
                const bool frozen = (tool == FREEZE);
                if(stick->frozen == frozen)
                    break; // no change, no undo step
                StoreUndo();
                stick->frozen = frozen;
                if(stick->view)
                    stick->view->SyncHandleVisibility();
                break;
            }
            case(ELONGATE):
            {
                StoreUndo();
                ArrowSelection();
                if(my_animation->CurrentFrame()->CurrentStick()==nullptr) break; // nothing to select (no stick in the frame)
                length_buffer = my_animation->CurrentFrame()->CurrentStick()->my_line.length();
                break;
            }
            case(MANIPULATE):
            {
                StoreUndo();
                ArrowSelection();
                if(my_animation->CurrentFrame()->CurrentStick()==nullptr) break; // nothing to select (no stick in the frame)
                length_buffer = my_animation->CurrentFrame()->CurrentStick()->my_line.length();

                break;
            }
            case(DRAWPOLY):
            {
                StickFigure *fig = my_animation->current_frame->stick_figures.isEmpty()
                        ? nullptr : my_animation->CurrentFrame()->CurrentStickFigure();
                float radius = PolyPickRadius();
                // second click of the base: close the line and open the vertex session
                if(fig != nullptr && fig->draw_count == 1){
                    DrawCmd(&coord,(int)tool);
                    poly_session_active = true;
                    poly_session_extends = false;
                    break;
                }
                StickData *session = PolySessionStick(StickData::POLYGON);
                if(poly_session_active && session != nullptr){
                    // Alt: delete the clicked vertex instead of adding one
                    if(IsHeld(HK_DELETE_POINT, event->modifiers())){
                        float dist = 0;
                        int vertex_idx = session->view->SelectPolygonPoint(coord, &dist);
                        if(vertex_idx >= 0 && dist <= radius){
                            StoreUndo();
                            session->view->DeletePolygonPoint(vertex_idx);
                        }
                        break;
                    }
                    // click on the starting point of the base = closing the polygon
                    if(QLineF(coord, session->my_line.p1()).length() <= radius){
                        FinishPolygonSession();
                        break;
                    }
                    StoreUndo(); // per-vertex granularity: each click undoes on its own
                    int insert_idx = poly_session_extends
                            ? session->view->NearestEdgeInsertIndex(coord)
                            : session->polygon_points.length();
                    session->view->ClearPolygonPreview();
                    session->view->AddPolygonPoint(coord, insert_idx);
                    break;
                }
                poly_session_active = false; // orphaned session (undo/frame change): start clean
                // existing vertex: Alt = delete, otherwise start dragging
                int vertex_idx = -1;
                StickData *hit = FindPolygonVertex(coord, &vertex_idx, StickData::POLYGON);
                if(hit != nullptr){
                    StoreUndo();
                    my_animation->UpdateSelection(hit);
                    if(IsHeld(HK_DELETE_POINT, event->modifiers()))
                        hit->view->DeletePolygonPoint(vertex_idx);
                    else
                        poly_drag_idx = vertex_idx;
                    break;
                }
                if(IsHeld(HK_EDIT_POINTS, event->modifiers()))
                    break; // Ctrl: the tool can only move existing vertices
                // click on the edge of an existing polygon: insert ONE vertex and
                // let it be dragged right away, exactly like the multiline (below).
                // It used to open a persistent session (poly_session_extends): the user's
                // NEXT click, often not meant as "add vertex",
                // silently inserted a second one -> "two vertices per click" on polygons
                // only (Group D). No session = one vertex per click, like the multilines.
                int insert_idx = -1;
                StickData *edge_hit = FindPolygonEdge(coord, &insert_idx, StickData::POLYGON);
                if(edge_hit != nullptr){
                    StoreUndo();
                    my_animation->UpdateSelection(edge_hit);
                    edge_hit->view->AddPolygonPoint(coord, insert_idx);
                    poly_drag_idx = insert_idx; // the drag adjusts the position right away
                    break;
                }
                // otherwise: first click of a new polygon
                DrawCmd(&coord,(int)tool);
                break;
            }
            case(DRAWMULTI):
            {
                StickFigure *fig = my_animation->current_frame->stick_figures.isEmpty()
                        ? nullptr : my_animation->CurrentFrame()->CurrentStickFigure();
                float radius = PolyPickRadius();
                // second click: closes the base (2 vertices) and opens the extension session
                if(fig != nullptr && fig->draw_count == 1){
                    DrawCmd(&coord,(int)tool);
                    poly_session_active = true;
                    poly_session_extends = false;
                    poly_session_resumed = false;
                    poly_branch_from = -1;
                    break;
                }
                StickData *session = PolySessionStick(StickData::MULTILINE);
                if(poly_session_active && session != nullptr){
                    int last = session->view->SceneVertices().length() - 1;
                    if(poly_branch_from >= last)
                        poly_branch_from = -1; // index no longer valid: back to the main line
                    float dist = 0;
                    int vertex_idx = session->view->SelectPolygonPoint(coord, &dist);
                    // Alt+click on a handle: delete the vertex (with the branches leaving it)
                    // even with the session open, as outside a session. The indices change, so
                    // the next point resumes from the main line
                    if(IsHeld(HK_DELETE_POINT, event->modifiers())){
                        if(vertex_idx >= 0 && dist <= radius){
                            StoreUndo();
                            session->view->ClearPolygonPreview();
                            poly_branch_from = -1;
                            if(!DeleteVertex(session, vertex_idx))
                                FinishPolygonSession(); // the whole stick is gone
                        }
                        break;
                    }
                    // click on a handle: the next point starts from there (P2 = resume the
                    // main line). No change to the data, so no undo
                    if(vertex_idx >= 0 && dist <= radius){
                        poly_branch_from = vertex_idx == last ? -1 : vertex_idx;
                        session->view->SetPolygonPreview(coord, last + 1, poly_branch_from,
                                                         poly_branch_from < 0 ? my_vertex_cap
                                                                              : qint32(StickData::CAP_ROUND));
                        break;
                    }
                    session->view->ClearPolygonPreview();
                    StoreUndo(); // per-vertex granularity, as for the polygon
                    if(poly_branch_from < 0)
                        session->view->AppendMultilineVertex(coord, my_vertex_cap);
                    else // the branch continues from the vertex just added
                        poly_branch_from = session->view->BranchMultilineVertex(poly_branch_from, coord);
                    break;
                }
                poly_session_active = false; // orphaned session: start clean
                // existing vertex: Alt = delete (below 2 vertices the whole stick
                // disappears), otherwise drag — or, if the mouse is released without dragging,
                // reopen the session for a branch from that vertex (mouseReleaseEvent)
                int vertex_idx = -1;
                StickData *hit = FindPolygonVertex(coord, &vertex_idx, StickData::MULTILINE);
                if(hit != nullptr){
                    if(IsHeld(HK_DELETE_POINT, event->modifiers())){
                        StoreUndo();
                        DeleteVertex(hit, vertex_idx);
                    }
                    else{
                        // the snapshot waits for the first real drag (mouseMoveEvent):
                        // a plain click must not leave an empty undo step
                        my_animation->UpdateSelection(hit);
                        poly_drag_idx = vertex_idx;
                        poly_drag_needs_undo = true;
                        poly_press_pos = event->pos();
                    }
                    break;
                }
                // near an existing segment: new point at the CENTRE of the nearest segment,
                // then the drag positions it
                int insert_idx = -1;
                StickData *edge_hit = FindPolygonEdge(coord, &insert_idx, StickData::MULTILINE);
                if(edge_hit != nullptr){
                    StoreUndo();
                    my_animation->UpdateSelection(edge_hit);
                    QPolygonF verts = edge_hit->view->SceneVertices();
                    QPointF mid = (verts[edge_hit->MultilineParents()[insert_idx]] + verts[insert_idx]) / 2.0;
                    edge_hit->view->AddPolygonPoint(mid, insert_idx);
                    poly_drag_idx = insert_idx; // the drag adjusts the position right away
                    break;
                }
                if(IsHeld(HK_EDIT_POINTS, event->modifiers()))
                    break; // Ctrl: only editing of existing multilines, no new drawing
                // otherwise: first click of a new multiline
                DrawCmd(&coord,(int)tool);
                break;
            }
            case(DRAW_IK):
            {
                StickFigure *fig = my_animation->current_frame->stick_figures.isEmpty()
                        ? nullptr : my_animation->CurrentFrame()->CurrentStickFigure();
                if(fig == nullptr) break;

                StickData *pending = IkPendingStart();
                if(ik_drawing && pending != nullptr){
                    // second click: validate the target and RE-DERIVE the start from the target's
                    // branch (FindIkTargetCandidate/ResolveIkStartForTarget). The first
                    // click picks a provisional start, but if several limbs share
                    // the anchor it can't know which one the user means: the target decides.
                    StickData *target = FindIkTargetCandidate(fig, pending, coord);
                    StickData *start  = target != nullptr
                            ? ResolveIkStartForTarget(target, pending->my_line.p1(), pending)
                            : nullptr;
                    if(target != nullptr && start != nullptr){
                        // NO StoreUndo here: creating a chain is ONE two-click gesture
                        // whose pre-gesture snapshot was already taken at the first click (below,
                        // before IK_START). A second snapshot split the undo in
                        // two: a single Undo reverted the commit but left the start stuck
                        // on IK_START (and the target on an orphaned role), so neither the start nor
                        // the target could be reselected for a new chain. With a
                        // single command, Undo brings everything back to IK_NONE in one go.
                        if(start != pending){
                            // the right start is on a different branch that shares the anchor:
                            // release the provisional one (wrong branch) and promote the real one
                            pending->ik_role = StickData::IK_NONE;
                            if(pending->view) pending->view->Refresh(0);
                            start->ik_role = StickData::IK_START;
                            if(start->view) start->view->Refresh(0);
                        }
                        CommitIkChain(start, target);
                        ik_drawing = false;
                        ClearIkPreviewItems(); // NOT CancelIkDrawing(): the role just
                                               // committed must not be undone
                    }
                    // invalid target: no mutation, keep waiting for another click
                    break;
                }

                // not in a session: a click on an existing target toggles it on/off (Alt =
                // delete the whole chain), otherwise a click on a suitable start opens
                // a new creation session
                StickData *existing_target = FindIkTargetHandle(fig, coord);
                if(existing_target != nullptr){
                    StoreUndo();
                    if(IsHeld(HK_DELETE_POINT, event->modifiers()))
                        ClearIkChain(existing_target->ik_start);
                    else
                        ToggleIkChain(existing_target);
                    break;
                }
                StickData *candidate = FindIkStartCandidate(fig, coord);
                if(candidate != nullptr){
                    StoreUndo();
                    candidate->ik_role = StickData::IK_START; // spec: the first click commits the role right away
                    my_animation->UpdateSelection(candidate);
                    if(candidate->view)
                        candidate->view->Refresh(0);
                    ik_drawing = true;
                    QPen preview_line_pen(Qt::black, 1, Qt::DotLine);
                    preview_line_pen.setCosmetic(true); // constant thickness at every zoom
                    ik_preview_line = new QGraphicsLineItem(QLineF(candidate->my_line.p1(), coord));
                    ik_preview_line->setPen(preview_line_pen);
                    ik_preview_line->setZValue(1000);
                    scene()->addItem(ik_preview_line);
                    // same cross as the persistent marker (drawForeground): size in
                    // scene units tied to handle_size and a COSMETIC pen, so it is clearly
                    // visible at every zoom. It used to be 10px with a non-cosmetic 1-unit pen:
                    // on a large scene at fit-zoom it was almost invisible (Group D bug).
                    float s = handle_size * 1.1f;
                    QPainterPath cross_path;
                    cross_path.moveTo(-s,-s); cross_path.lineTo(s,s);
                    cross_path.moveTo(s,-s); cross_path.lineTo(-s,s);
                    QPen cross_pen(QColor(220, 30, 30), 2.5);
                    cross_pen.setCosmetic(true);
                    ik_preview_cross = new QGraphicsPathItem(cross_path);
                    ik_preview_cross->setPen(cross_pen);
                    ik_preview_cross->setZValue(1000);
                    ik_preview_cross->setPos(coord);
                    scene()->addItem(ik_preview_cross);
                    break;
                }
                // otherwise: click on empty space, discarded (spec)
                break;
            }
    }
    }
    UpdateIkOverlay(); // a DRAW_IK click can create/activate/delete a chain
    //QGraphicsView::mousePressEvent(event);
}

/**
 * @details The canvas keyboard shortcuts:
 * - Draw mode: Ctrl+D drops the pixel selection; Esc/Enter close (Enter) or drop (Esc) an
 *   open polygon selection, otherwise leave draw mode. Nothing else reaches the canvas.
 * - Vector/morph mode: VectorKeyPress() takes Esc/Enter/Delete first.
 * - Delete/Cancel: selected vector nodes, then Ctrl-selected vertices, then the
 *   multi-selection go first; otherwise the selected stick: if it's the figure's master
 *   (and other layers exist) the whole figure goes via DeleteStickFigure(), otherwise just
 *   that stick via StickFigure::DeleteStick(), pruning the removed sticks from total_sticks
 *   and moving selection to the parent. Every delete path takes StoreUndo() first.
 * - Escape: dissolves a multi-selection; else cancels a half-drawn stick
 *   (StickFigure::CancelDrawing(), no snapshot), ends a DRAWPOLY/DRAWMULTI vertex session
 *   (a new DRAWMULTI line is then deleted, after StoreUndo()), or cancels an IK chain draw.
 * - Return/Enter: finishes a DRAWPOLY/DRAWMULTI vertex session.
 * - Space (held): drags the selection with the cursor; one StoreUndo() at the press.
 */
void MyView::keyPressEvent(QKeyEvent *event)
{
    // the keys below are the defaults: the user can change them (ShortcutOf())
    const int shortcut = ShortcutOf(event);
    // draw mode: Esc/Enter leave the session. Ctrl+Z/Y are handled by the constructor's
    // QShortcuts (which consume the key before it gets here) and drive the session-local undo
    if(draw_mode){
        if(shortcut == SC_DESELECT_PIXELS){
            DiscardPixelSelection(); // discard the pixel selection (spec)
            return;
        }
        if(shortcut == SC_CANCEL || shortcut == SC_FINISH){
            if(draw_sel_gesture == 6) // an open polygon selection: Enter closes it, Esc drops it
                FinishPolySelection(shortcut == SC_FINISH);
            else
                ExitDrawMode();
        }
        return;
    }
    if(VectorKeyPress(event))
        return;
    switch(shortcut)
    {
        case SC_DELETE:
        {
            // selected vector anchors go first, then Ctrl-selected vertices: the stick only after them
            if(DeleteSelectedVectorNodes())
                break;
            // vertices selected with Ctrl: Del deletes those, not the stick
            if(DeleteSelectedVertices())
                break;
            // with a multi-selection the Del key deletes all the selected figures
            if(MultiSelectionActive()){
                DeleteMultiSelection();
                break;
            }
            if(scene()->selectedItems().count() == 1 && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
                    && my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==0)
            {
                StickGraphicsItem *item = (StickGraphicsItem*)scene()->selectedItems()[0];//object selected in the scene
                StickData *item_data = item->data;
                int idx = my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.indexOf(item_data);        // matching index in the ordered list of objects
                // the item selected in the scene may not belong to the current stickfigure:
                // without this check stick_list[-1] reads out of bounds (the undo must be taken
                // AFTER, so an empty Delete doesn't leave a snapshot with no change on the stack)
                if(idx < 0)
                    break;
                StoreUndo();
                // if it is the master stick and there are other stickfigures, delete the whole stickfigure
                if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list[idx] == my_animation->CurrentFrame()->CurrentStickFigure()->master_stick &&
                        my_animation->current_frame->stick_figures.count()>1)
                {
                    //take from the graphical list the selected item linked to the stickfigure
                    QListWidgetItem * associated_item = my_animation->CurrentFrame()->CurrentStickFigure()->linked_item;
                    my_stick_figure_widget_list->clearSelection();
                    associated_item->setSelected(true);
                    //delete the stickfigure
                    DeleteStickFigure();
                }
                //otherwise delete the single stick and update the layer icon
                else if(my_stick_figure_widget_list->selectedItems().count()==1)
                {
                    StickData* next_current_stick = my_animation->CurrentFrame()->CurrentStick()->parent;
                    // this list is used to remove all the deleted sticks from total_sticks
                    QList<StickData*> old_stick_list = my_animation->CurrentFrame()->CurrentStickFigure()->stick_list;
                    my_animation->CurrentFrame()->CurrentStickFigure()->DeleteStick( idx);
                    QList<StickData*> survivors = my_animation->CurrentFrame()->CurrentStickFigure()->stick_list;
                    for(StickData*s:old_stick_list){
                        if(!survivors.contains(s)){
                            my_animation->CurrentFrame()->total_sticks.removeAll(s);
                        }
                    }
                    my_animation->CurrentFrame()->num_of_items = my_animation->CurrentFrame()->total_sticks.length();
                    my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
                    my_stick_figure_widget_list->selectedItems()[0]->setIcon(*my_animation->CurrentFrame()->CurrentStickFigure()->stick_figure_icon);
                    my_animation->CurrentFrame()->CurrentStick() = next_current_stick;
                }
                my_animation->current_frame->UpdateIcon();
                // destroy the object
                qDebug("item deleted");
            }
            break;
        }
        case SC_CANCEL:
        {
            if(MultiSelectionActive()){
                ClearMultiSelection(); // Esc dissolves the multi-selection (spec)
                break;
            }
            switch(tool)
            {
                case(DRAW):
                case DRAWCIRCLE:
                case DRAWFREEHAND: // Esc before the 2nd click discards the half-drawn yellow preview
                case DRAWTEXT:     // same for text (after the 2nd click there is the prompt, not an Esc)
                case DRAWVECTOR:   // before the 2nd click; after it, Esc ends vector mode (VectorKeyPress())
                {
                    if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr &&
                            my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1)
                    {
                        my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
                    }
                    break;
                }
                case(DRAWPOLY):
                {
                    // before the second click of the base Esc cancels as for the other
                    // DRAW* tools; once the base is complete it only ends the vertex session
                    if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr &&
                            my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1)
                    {
                        my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
                        poly_session_active = false;
                    }
                    else if(poly_session_active)
                    {
                        FinishPolygonSession();
                    }
                    break;
                }
                case(DRAWMULTI):
                {
                    // for the multiline Esc CANCELS the drawing (spec): the half-drawn base is
                    // discarded as for the DRAW* tools, an already committed stick is deleted
                    if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr &&
                            my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1)
                    {
                        my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
                        poly_session_active = false;
                    }
                    else if(poly_session_active)
                    {
                        // a session reopened on an already finished line (click on a
                        // handle) only adds branches: Esc closes it, it doesn't throw the line away
                        StickData *session = poly_session_resumed ? nullptr
                                                                  : PolySessionStick(StickData::MULTILINE);
                        FinishPolygonSession();
                        if(session != nullptr){
                            StoreUndo();
                            DeleteWholeStick(session);
                        }
                    }
                    break;
                }
                case(DRAW_IK):
                {
                    if(ik_drawing)
                        CancelIkDrawing();
                    break;
                }
            }
            break;
        }
        case SC_FINISH:
        {
            if((tool == DRAWPOLY || tool == DRAWMULTI) && poly_session_active)
                FinishPolygonSession();
            break;
        }
        case SC_DRAG_SELECTION:
        {
            // Space held down: drags the selection (one or more figures) following the
            // cursor, as if it were grabbed by the master stick (spec). A single undo
            // entry for the gesture; the movement happens in mouseMoveEvent while it is held.
            if(ToolUsesSelection() && HasActiveSelection() && !event->isAutoRepeat()){
                StoreUndo();
                space_dragging = true;
                starting_coord = coord; // `coord` is updated by every mouseMoveEvent
            }
            break;
        }
    }

    QGraphicsView::keyPressEvent(event);
}

/**
 * @details Only job: releasing the SC_DRAG_SELECTION key (Space by default) ends the drag-by-master gesture and refreshes the
 * moved figures' icons and the selection decorations.
 */
void MyView::keyReleaseEvent(QKeyEvent *event)
{
    // any key but a modifier, and not the pressed one: "!" comes up as "1" when Shift is released first
    const bool modifier = event->key() >= Qt::Key_Shift && event->key() <= Qt::Key_Alt;
    if(space_dragging && !modifier && !event->isAutoRepeat()){
        space_dragging = false;
        for(StickFigure *S : SelectedFigures()){
            S->UpdateIcon();
            if(S->linked_item)
                S->linked_item->setIcon(*S->stick_figure_icon);
        }
        if(my_animation->current_frame != nullptr)
            my_animation->current_frame->UpdateIcon();
        UpdateSelectionDecorations();
    }
    QGraphicsView::keyReleaseEvent(event);
}

/**
 * @details Phase 3 pen pressure. During a draw session a stylus generates QTabletEvent
 * *and* (because we don't accept it) a synthesized QMouseEvent that follows and does the
 * actual painting — so this override's only job is to latch the pen's current pressure into
 * draw_pressure_val, which PressureFactor() (via StampBrush()/PaintStrokeSegment(), each gated
 * by its own draw_pressure_size/draw_pressure_opacity checkbox) reads a moment later. Outside
 * draw mode we ignore the tablet entirely and let the synthesized mouse path run as before.
 * A mouse (no tablet events) never touches draw_pressure_val, which the stroke reset keeps
 * at 1.0, so mouse input stays full-pressure.
 */
void MyView::tabletEvent(QTabletEvent *event)
{
    if(draw_mode && !draw_adjusting)
        draw_pressure_val = qBound(0.0, event->pressure(), 1.0);
    event->ignore(); // deliberately not accepted: Qt synthesizes the QMouseEvent that draws
}

/**
 * @details A double click ends a DRAWPOLY/DRAWMULTI vertex session, and vector draw mode.
 * The first press of the pair has already been delivered to mousePressEvent() and has
 * placed the final vertex, so closing the session is all that's left to do. Every other
 * vector gesture (a Ctrl edit, the lasso, a bucket) takes it as the press it replaces:
 * re-grabbing an anchor right after clicking it is a double click to Qt.
 */
void MyView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // vector draw mode: the first press of the pair placed the last anchor; the double click leaves
    if(event->button() == Qt::LeftButton && vector_tool == VT_PEN){
        ExitVectorMode();
        return;
    }
    // draw mode polygon selection: the first press of the pair placed the last vertex
    if(event->button() == Qt::LeftButton && draw_mode && draw_sel_gesture == 6){
        FinishPolySelection(true);
        return;
    }
    MapMyCoords(coord, event->pos());
    if(event->button() == Qt::LeftButton && VectorMousePress(event))
        return;
    if(event->button() == Qt::LeftButton && (tool == DRAWPOLY || tool == DRAWMULTI)
            && poly_session_active){
        FinishPolygonSession();
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}
/**
 * @details Picking routine behind the NOTOOL/CLAMP/ELONGATE/MANIPULATE tools: asks the
 * Animation which stick is under `coord` (Animation::UpdateSelection()), then mirrors
 * that choice into the layer list widget and announces it (SelectionChanged(), which the
 * Variations tab follows). Bails out on an empty frame so the CurrentStickFigure()
 * dereferences below are always safe.
 */
void MyView::ArrowSelection(float frozen_penalty){
    if(my_animation->CurrentFrame()->stick_figures.isEmpty())
        return;
    if(my_animation->CurrentFrame()->total_sticks.empty())
        return;
    my_animation->UpdateSelection(coord, frozen_penalty);
    my_stick_figure_widget_list->clearSelection();
    my_animation->CurrentFrame()->CurrentStickFigure()->linked_item->setSelected(true);
    my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(my_animation->CurrentFrame()->CurrentStickFigure()->linked_item));
    emit SelectionChanged();
    //dbg_lbl->setText(QString::number(my_animation->CurrentFrame()->CurrentStick()->order));
}
/**
 * @details Drawing a stick takes two clicks, tracked by the figure's draw_count.
 * First click: StickFigure::StartDrawing() creates the StickData, FramePresenter::
 * AttachView() gives it a live view on the scene, and `mode` sets the resulting shape
 * (CIRCLE/RECT/TAPER/TRAPEZOID/IMAGE) plus its pen/slider parameters. Second click:
 * StickFigure::EndDrawing() fixes the free end, the endpoint handles go on the scene and
 * the stick is appended to the frame's total_sticks z-order list. In between,
 * mouseMoveEvent() calls StickFigure::PreviewDrawing() so the free end follows the mouse.
 */
void MyView::DrawCmd(QPointF* point, int mode)
{
    if(!my_animation->current_frame->stick_figures.isEmpty() && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr)
    {

        if(my_animation->CurrentFrame()->CurrentStickFigure()->draw_count == 0){
            StoreUndo();

            my_animation->CurrentFrame()->CurrentStickFigure()->StartDrawing(point, my_pen, my_brush);
            StickData *new_stick = my_animation->CurrentFrame()->CurrentStick();
            // the stick constructor already sets new_stick->view: the scene proper
            // receives the item inside AttachView(), without a separate addItem()
            FramePresenter::AttachView(new_stick, scene());
            if(!my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty()){
               new_stick->view->selected = false;
               new_stick->view->Refresh(0);
            }
            new_stick->view->selected = true;
            new_stick->hard_top = hard_top_check->isChecked();
            new_stick->hard_bottom = hard_bottom_check->isChecked();
            new_stick->pen = my_pen;
            new_stick->brush_follows_stick = my_brush_follows_stick; // like pen/brush: inherited from the current state
            new_stick->texture_tiled = my_texture_tiled;
            new_stick->stroke_brush = my_stroke_brush;
            // if we are using the tool to generate circles we change the stick's type
            if(mode == DRAWCIRCLE){
                new_stick->stick_type = StickData::CIRCLE;
            }
            else if(mode == DRAWRECT){
                new_stick->stick_type = StickData::RECT;
                new_stick->img_w_scale = advanced_rect_slider->value();
                new_stick->pen.setJoinStyle(Qt::MiterJoin);
            }
            else if(mode == DRAWTAPER){
                new_stick->stick_type = StickData::TAPER;
                new_stick->img_h_scale = taper_h_slider->value();
                new_stick->img_w_scale = taper_w_slider->value();
            }
            else if(mode == DRAWTRAPEZOID){
                new_stick->stick_type = StickData::TRAPEZOID;
                new_stick->img_h_scale = taper_h_slider->value();
                new_stick->img_w_scale = taper_w_slider->value();
                new_stick->pen.setJoinStyle(Qt::MiterJoin);
            }
            else if(mode == DRAWIMG){
                new_stick->stick_type = StickData::IMAGE;
                new_stick->SetSingleImage(*image_draw_buffer, image_name_buffer);

            }
            else if(mode == DRAWPOLY){
                new_stick->stick_type = StickData::POLYGON;
            }
            else if(mode == DRAWMULTI){
                new_stick->stick_type = StickData::MULTILINE;
                // width/curvature for the two initial endpoints (virtual indices 0 and 1)
                new_stick->vertex_widths << my_pen.widthF() << my_pen.widthF();
                new_stick->vertex_curvatures << 0.0f << 0.0f;
                new_stick->vertex_caps << my_vertex_cap << my_vertex_cap;
            }
            else if(mode == DRAWVECTOR){
                // the shapes come in vector mode, after the 2nd click: until then the skeleton
                // is the preview of the gesture
                new_stick->stick_type = StickData::VECTOR;
            }
            else if(mode == DRAWTEXT){
                // the text comes at the 3rd step (after the 2nd click, below): while it is empty
                // the stick paints its spine, which is exactly the preview of the gesture
                new_stick->stick_type = StickData::TEXT;
            }
            else if(mode == DRAWFREEHAND){
                // during the 2-click gesture the stick stays a LINE painted in YELLOW: it is
                // only a preview to see where it is being placed, like a normal
                // stick. At the second click it becomes an invisible FREEHAND (see below) before
                // entering draw mode; no image placeholder is needed while it is a LINE
                QPen preview_pen(Qt::yellow);
                preview_pen.setWidth(qMax(2, my_pen.width()));
                preview_pen.setCapStyle(Qt::RoundCap);
                new_stick->pen = preview_pen;
            }

           qDebug("Draw 1 = %f, %f",point->x(),point->y());
        }
        else if(my_animation->CurrentFrame()->CurrentStickFigure()->draw_count >0)
        {
            my_animation->CurrentFrame()->CurrentStickFigure()->EndDrawing(point);
            scene()->addItem(my_animation->CurrentFrame()->CurrentStick()->view->stick_handle[0]);
            scene()->addItem(my_animation->CurrentFrame()->CurrentStick()->view->stick_handle[1]);
            // if this is the first stick of the stickfigure (= its master), colour the handle
            // green: StartDrawing() can't do it by itself (no view exists yet at that point,
            // see its comment), so it falls to this call right after AttachView()
            if(my_animation->CurrentFrame()->CurrentStick() == my_animation->CurrentFrame()->CurrentStickFigure()->master_stick){
                my_animation->CurrentFrame()->CurrentStick()->view->stick_handle[0]->setBrush(QBrush(Qt::green));
                my_animation->CurrentFrame()->CurrentStick()->view->stick_handle[0]->setZValue(101);
            }
            qDebug("Draw 2 = %f, %f",point->x(),point->y());
            // 3rd step of the text: entering the content. It must come BEFORE UpdateIcon/
            // UpdateTab/UpdateSelection below: they are what mirrors the stick into the
            // panel (Animation::UpdateSliders -> refresh_text_panel) and redraws
            // the frame preview, so the text must already be there. Cancelling (or
            // confirming empty) discards the stick just created, like an Esc mid-
            // drawing: the 1st click's StoreUndo() already covers the whole operation, and
            // DeleteWholeStick() updates the figure and frame icons by itself
            if(mode == DRAWTEXT){
                StickData *ts = my_animation->CurrentFrame()->CurrentStick();
                bool confirmed = false;
                QString typed = QInputDialog::getMultiLineText(this, tr("Text stick"),
                                                               tr("Text:"), QString(),
                                                               &confirmed);
                if(!confirmed || typed.isEmpty()){
                    DeleteWholeStick(ts);
                    return;
                }
                ts->text = typed;
                if(ts->view) ts->view->Refresh(0);
            }
            my_animation->current_frame->UpdateIcon();
            my_animation->UpdateTab(my_animation->CurrentFrame()->CurrentStick()->stick_type);
            // add it to the total scene list
            my_animation->current_frame->total_sticks.append(my_animation->CurrentFrame()->CurrentStick());
            my_animation->UpdateSelection(my_animation->CurrentFrame()->CurrentStick());

            // the freehand enters draw mode right after the second click (spec). Now that
            // the position is fixed, the yellow LINE preview becomes an invisible FREEHAND
            // (NoPen); EnterDrawMode() assigns it the canvas. The creation already did
            // StoreUndo() above, so another one isn't needed
            // the vector stick enters vector draw mode right after its 2nd click (spec); the 1st
            // click's StoreUndo() covers the stick, every anchor then takes its own step
            if(mode == DRAWVECTOR)
                EnterVectorMode();
            if(mode == DRAWFREEHAND){
                StickData *fh = my_animation->CurrentFrame()->CurrentStick();
                fh->stick_type = StickData::FREEHAND;
                fh->pen.setStyle(Qt::NoPen);
                EnterDrawMode(fh, false);
            }
        }
    }
    else
    {
        QMessageBox::about(this,"error","no stickfigure layer present, please add a stickfigure");
    }


}

// ===================== Freehand draw mode ============================================
// A FREEHAND stick (StickData::FREEHAND, stickdata.h) is an IMAGE-like raster stick. Draw
// mode paints it in place on a D x D canvas (D = the enter-time viewport's diagonal), rotated
// with the stick (draw_theta) so it covers the visible rect (draw_region) at any angle; on exit
// every layer is cropped to its drawn area and the stick re-anchored. Each layer keeps its own
// image; only the active one is the full working canvas (draw_layer_canvas, LoadDrawCanvas()).
// mouse->pixel goes through draw_disp_inv plus half the canvas (SceneToCanvas()), pixel->scene
// through draw_disp; draw_disp includes the stick's global and inherited transforms (draw_branch),
// and draw_px_scale stick units per pixel keep the pixel count fixed under them.
//
// Lifecycle:   DrawCmd()'s DRAWFREEHAND branch (the Freehand toolbar tool) creates the
//              invisible 2-click stick and calls EnterDrawMode(); ExitDrawMode() (Esc/Enter,
//              any tool switch, or a save/load/render that must finalize the image) crops and
//              re-anchors it. draw_mode gates every mouse/key event in the input overrides.
// Painting:    mousePressEvent/mouseMoveEvent stamp the brush along the drag — StampBrush()
//              (one dab, built by BrushDab() from draw_brush_stamp; MakeRoundBrush() only
//              builds the default round tip) via PaintStrokeSegment() (spacing +
//              interpolation). tabletEvent() latches pen pressure into draw_pressure_val
//              (Phase 3); the eraser composites DestinationOut.
// Undo:        a draw-local chain (PushDrawUndo()/DrawStrokeUndo()/DrawStrokeRedo()), driven
//              by MyView::Undo()/Redo() while draw_mode is on — it NEVER touches the frame
//              undo_stack (one frame-undo entry, taken at EnterDrawMode(), reverts the session).
// Beneficiaries: the Freehand toolbar button (widget.cpp on_drawFreehandBtn_clicked) and the draw-mode
//              controls (widget.cpp: the tool palette with the pixel-selection tools documented in
//              the next section, advanced_draw_tab's layers, BuildBrushTab()'s size/opacity/colour/pressure).
//
// ponytail: 1px == 1 scene unit (draw_px_scale stick units) unless a global transform rotates,
// shears or scales non-uniformly: then a pixel is only roughly 1 scene unit; screen-DPI-independent,
// and pan/zoom are frozen for the session (the canvas is fixed to the viewport captured on entry).
// Wider-than-viewport or re-scaled-resolution painting is out of scope for Phase 1.

/// @details Soft round grayscale-alpha stamp: opaque core, feathered edge. Rebuilt whenever
/// hardness or roundness change (the panel does it) and re-scaled per dab; the color is applied
/// at stamp time, not here. Hardness is where the gradient stops being fully opaque, so 100%
/// is a hard-edged disc and 0% feathers from the very centre. Roundness squashes the whole tip
/// — feather included — via the painter transform, so the mask stays square and the caller's
/// uniform scaling keeps working; the tip's rotation is NOT baked in (see StampBrush()).
QImage MyView::MakeRoundBrush(int size, int hardness, int roundness)
{
    if(size < 1) size = 1;
    QImage mask(size, size, QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    QRadialGradient g(size/2.0, size/2.0, size/2.0);
    g.setColorAt(0.0, QColor(0,0,0,255));
    // the core must sit BELOW 1.0: setColorAt() replaces a stop at the same position,
    // so at hardness 100 it would eat the transparent edge stop and give the softest
    // possible tip instead of the hardest. At 0.99 the feather is less than a pixel wide.
    g.setColorAt(qMin(0.99, qBound(0, hardness, 100)/100.0), QColor(0,0,0,255));
    g.setColorAt(1.0, QColor(0,0,0,0));
    QPainter p(&mask);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.translate(size/2.0, size/2.0);
    p.scale(1.0, qBound(1, roundness, 100)/100.0);
    p.translate(-size/2.0, -size/2.0);
    p.drawEllipse(0, 0, size, size);
    p.end();
    // same shape as the imported tips (MaskToStamp): only a stamp's alpha matters,
    // so keep it at 8 bit instead of 32 — here it is little data (128x128), but it is the format
    // every consumer expects to be able to receive interchangeably
    return mask.convertToFormat(QImage::Format_Alpha8);
}

/// @details Pen pressure (0..1 from tabletEvent) is remapped so a "normal", half-way press
/// (0.5) reproduces the dialled-in size/opacity exactly, instead of always undershooting it
/// (a plain 0..1 multiplier would make even a firm press cut the selected value in half).
/// Harder than normal scales up to 2x at full pressure; softer than normal scales down toward 0.
double MyView::PressureFactor() const
{
    return draw_pressure_val / 0.5;
}

/// @details The loose draw_brush_* fields as the one struct that describes a brush, so draw mode
/// and a stick's brush BORDER stamp through the same BrushDab(). They stay loose fields because
/// each is wired to its own control in the Brush tab; this is the assembly point.
BrushStroke MyView::DrawBrush() const
{
    BrushStroke brush;
    brush.stamp = draw_brush_stamp;
    brush.color = FillColor(); // the Style column's fill colour, as the bucket uses
    brush.size = draw_brush_size;
    brush.opacity = qBound(0, draw_brush_opacity, 100)/100.0;
    brush.spacing = draw_brush_spacing;
    brush.angle = draw_brush_angle;
    brush.size_jitter = draw_brush_size_jitter;
    brush.angle_jitter = draw_brush_angle_jitter;
    return brush;
}

/// @details One brush dab centered at a canvas-pixel point, built by BrushDab() (abrbrush.cpp)
/// and composited here: the eraser clears instead of painting (DestinationOut). Size and opacity
/// each read pen pressure only when their own checkbox (draw_pressure_size /
/// draw_pressure_opacity) is on — the two are independent, so e.g. pressure can drive size
/// while opacity stays fixed at the dialled-in value, or vice versa.
QRect MyView::StampBrush(QPainter &canvas_painter, const QPointF &canvas_px)
{
    qreal dab_opacity = 1.0;
    QImage dab = BrushDab(DrawBrush(),
                                draw_pressure_size    ? PressureFactor() : 1.0,
                                draw_pressure_opacity ? PressureFactor() : 1.0,
                                &dab_opacity, &draw_dab_cache);
    if(dab.isNull())
        return QRect();

    // eraser softness: the dab's alpha times a round feather (hardness = 100 - softness) over
    // the dab's square, so any tip, .abr ones included, erases with a soft rim.
    // ponytail: the feather is fitted to the dab's bounding square, which a rotated tip enlarges,
    // so a tilted tip feathers a little less.
    // The mask is rebuilt only when the softness changes, and the feathered dab only when the
    // dab itself does (a cached dab keeps its cacheKey()).
    if(draw_eraser && draw_eraser_softness > 0){
        if(draw_feather_softness != draw_eraser_softness){
            draw_feather_mask = MakeRoundBrush(128, 100 - draw_eraser_softness, 100);
            draw_feather_softness = draw_eraser_softness;
            draw_feathered_from = 0;
        }
        if(draw_feathered_from != dab.cacheKey() || draw_feathered_dab.isNull()){
            draw_feathered_from = dab.cacheKey();
            QPainter sp(&dab);
            sp.setRenderHint(QPainter::SmoothPixmapTransform);
            sp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            sp.drawImage(dab.rect(), draw_feather_mask);
            sp.end();
            draw_feathered_dab = dab;
        }
        dab = draw_feathered_dab;
    }

    // the rotated dab is larger than s: centre it on its actual dimensions, not on s
    const QPointF top_left(canvas_px.x() - dab.width()/2.0, canvas_px.y() - dab.height()/2.0);

    // pattern mode (the Style column's fill is a pattern or an image): the dab is only the
    // stencil, its pixels come from the texture placed on the canvas (CanvasPaint()). No smooth
    // transform, so a pixel-art tile stays crisp. The eraser ignores it.
    if(!draw_eraser && my_brush.style() == Qt::TexturePattern){
        QImage stencil(dab.size(), QImage::Format_ARGB32_Premultiplied);
        stencil.fill(Qt::transparent);
        QPainter sp(&stencil);
        sp.fillRect(stencil.rect(), CanvasPaint(top_left));
        sp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        sp.drawImage(0, 0, dab);
        sp.end();
        dab = stencil;
    }

    canvas_painter.setOpacity(dab_opacity);
    canvas_painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // ponytail: a translate-only drawImage snaps to whole pixels (even with SmoothPixmapTransform),
    // which made soft strokes grainy; a 1e-3 px stretch forces Qt's bilinear path so the dab keeps
    // its sub-pixel position. Costs ~1.3-3x per dab (measured: 40 px dab 0.75 -> 2.4 us).
    canvas_painter.drawImage(QRectF(top_left, QSizeF(dab.width() + 1e-3, dab.height())),
                             dab, QRectF(dab.rect()));
    return QRectF(top_left, QSizeF(dab.size())).toAlignedRect();
}

/// Moves each pixel of @p region toward the same pixel of @p target by the dab's coverage (alpha of
/// @p dab) times @p strength: region += (target - region) * weight. All three are premultiplied
/// ARGB32 of one size. Premultiplied channels blend linearly; the clamp to alpha only absorbs the
/// integer rounding.
static void PullTowards(QImage &region, const QImage &target, const QImage &dab, double strength)
{
    const int k = qRound(qBound(0.0, strength, 1.0) * 256); // 256 = all the way
    for(int y = 0; y < region.height(); y++){
        QRgb *out = reinterpret_cast<QRgb*>(region.scanLine(y));
        const QRgb *to = reinterpret_cast<const QRgb*>(target.constScanLine(y));
        const QRgb *cover = reinterpret_cast<const QRgb*>(dab.constScanLine(y));
        for(int x = 0; x < region.width(); x++){
            // w = brush coverage here times strength: 0 keeps the pixel, 256 replaces it, the soft rim is low
            const int w = qAlpha(cover[x]) * k / 255;
            if(w == 0)
                continue;
            const QRgb s = out[x], t = to[x];
            // weighted average: from 100 toward a target of 200 with w = 64 (a quarter) gives 125
            auto mix = [w](int a, int b){ return a + (b - a) * w / 256; };
            const int alpha = mix(qAlpha(s), qAlpha(t));
            // premultiplied pixels: a colour channel may never exceed alpha
            out[x] = qRgba(qMin(alpha, mix(qRed(s), qRed(t))), qMin(alpha, mix(qGreen(s), qGreen(t))),
                           qMin(alpha, mix(qBlue(s), qBlue(t))), alpha);
        }
    }
}

/// @brief GIMP's Dodge/Burn transfer curve on one sRGB channel value (0..1); @p exposure is
///        positive for dodge and negative for burn.
/// @details The three ranges match GIMP's ('Shadows' lifts/crushes the dark end, 'Midtones'
/// bends the gamma, 'Highlights' scales the bright end) and keep 0/1 fixed where the tool's
/// range does not target them, so the tool tones the paint instead of painting white or black.
static double ToneValue(double v, double exposure, int range)
{
    // v: 0 = black, 1 = white; exposure: 0..1 lightens (dodge), 0..-1 darkens (burn)
    // exposure is scaled to a third everywhere except midtone dodge
    v = qBound(0.0, v, 1.0);
    double out;
    switch(range){
    case MyView::TONE_SHADOWS:
        if(exposure >= 0){
            // add a share f of the distance to white: black is lifted most, white stays white
            const double factor = exposure / 3.0;
            out = factor + v - factor * v;
        } else {
            // all darker than f turns black, the rest is stretched back over 0..1, so white stays white
            const double factor = -exposure / 3.0;
            out = v < factor ? 0.0 : (v - factor) / (1.0 - factor);
        }
        break;
    case MyView::TONE_HIGHLIGHTS:
        // plain multiplication: bright values move by the largest amount, black stays black
        out = v * (1.0 + exposure / 3.0);
        break;
    default: { // TONE_MIDTONES
        // gamma curve v^factor: below 1 lightens, above 1 darkens; 0 and 1 stay, the middle moves most
        const double factor = exposure < 0 ? 1.0 - exposure / 3.0 : 1.0 / (1.0 + exposure);
        out = pow(v, factor);
        break;
    }
    }
    return qBound(0.0, out, 1.0);
}

/// @brief Applies ToneValue() to a premultiplied pixel's colour channels, keeping its alpha.
static QRgb TonePixel(QRgb src, double exposure, int range)
{
    const int a = qAlpha(src);
    if(a == 0)
        return src;
    // stored colour is already multiplied by alpha: divide to get the real colour, tone it, multiply back
    auto channel = [a, exposure, range](int premul){
        const double v = premul / double(a);
        return qBound(0, qRound(ToneValue(v, exposure, range) * a), a);
    };
    return qRgba(channel(qRed(src)), channel(qGreen(src)), channel(qBlue(src)), a);
}

/// @brief Moves a premultiplied pixel's HSL saturation in @p mode, keeping its hue, lightness and
///        alpha. @p keep is the product of (1 - weight) over the dabs so far: 1 = untouched, 0 = all the way.
/// @details Desaturate multiplies the saturation s by keep. Saturate divides its odds s / (1 - s) by
///          keep, so s never passes 1 and a barely tinted pixel stays barely tinted. Both compose:
///          two dabs equal one with the product of their keeps. A neutral pixel has no hue to boost
///          and is returned as it is (hue 0 would turn it red).
static QRgb SpongePixel(QRgb src, double keep, int mode)
{
    const int a = qAlpha(src);
    if(a == 0)
        return src;
    // 1) undo the premultiplication to get the real colour, each channel 0..1
    const double r = qRed(src) / double(a);
    const double g = qGreen(src) / double(a);
    const double b = qBlue(src) / double(a);
    // 2) RGB to HSL; lightness is midway between the largest and smallest channel
    const double mx = qMax(r, qMax(g, b));
    const double mn = qMin(r, qMin(g, b));
    const double l = (mx + mn) / 2.0;
    const double delta = mx - mn; // their distance, 0 = grey
    if(delta <= 0.0)
        return src;
    // hue = place on the colour wheel: the largest channel, plus how far it leans to a neighbour (0..6)
    double h;
    if(mx == r)
        h = (g - b) / delta + (g < b ? 6.0 : 0.0);
    else if(mx == g)
        h = (b - r) / delta + 2.0;
    else
        h = (r - g) / delta + 4.0;
    h /= 6.0; // now 0..1
    // saturation = delta relative to the largest delta possible at this lightness
    double s = delta / (1.0 - qAbs(2.0 * l - 1.0));
    // 3) change only the saturation; hue and lightness are reused as they are
    s = mode == MyView::SPONGE_SATURATE ? s / (s + (1.0 - s) * keep) : s * keep;
    // 4) HSL back to RGB: q and p are the highest and lowest channel value for the new saturation
    const double q = l < 0.5 ? l * (1.0 + s) : l + s - l * s;
    const double p = 2.0 * l - q;
    auto hue = [p, q](double t){
        t -= floor(t);
        if(t < 1.0 / 6.0)
            return p + (q - p) * 6.0 * t;
        if(t < 0.5)
            return q;
        if(t < 2.0 / 3.0)
            return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };
    // each channel is read off the same wheel: red a third of a turn ahead of the hue, blue a third behind
    auto channel = [a](double v){ return qBound(0, qRound(v * a), a); };
    return qRgba(channel(hue(h + 1.0 / 3.0)), channel(hue(h)), channel(hue(h - 1.0 / 3.0)), a);
}

/// @details The brush gives the footprint, the tools only differ in what they do to the pixels
/// under the dab, weighted by its coverage and opacity (pen pressure included):
/// - smudge: pull toward the paint it carries, the result of its previous dab
///   (draw_smudge_carry), so with force 100 the pixels are dragged whole and with less they thin
///   out along the stroke;
/// - blur: pull toward their own blurred value (BlurImage(), the Blur layer option's), at a reach
///   of an eighth of the dab, so a bigger brush blurs wider; the source is padded so the dab's
///   rim does not fade;
/// - burn/dodge: apply the GIMP-style exposure curve (ToneValue()) from the press-time canvas
///   snapshot (draw_tone_source) through the stroke's max brush coverage (draw_tone_mask).
///   Overlapping dabs in one stroke do not compound (GIMP's constant application mode), so a
///   stroke applies its exposure once and separate passes build up; the curve's range
///   (Shadows/Midtones/Highlights) sets which tones move most. Alpha is untouched.
/// - sponge: every dab moves the pixel's HSL saturation toward gray (Desaturate) or up (Saturate,
///   SpongePixel()), weighted by its coverage, opacity and flow; alpha is untouched. The dabs add up
///   in a 16-bit mask (draw_sponge_keep) over a snapshot (draw_sponge_source): rounding the canvas
///   to 8 bits at each dab lost every change under half a level, so a low flow or a soft rim
///   stalled. Snapshot and mask outlive the stroke, until anything else writes the canvas.
/// The dab is placed on whole pixels (unlike StampBrush()), which a resampling tool does not show.
QRect MyView::FilterDab(const QPointF &canvas_px)
{
    // the active tool's 0..100 option, turned into 0..1
    double strength = draw_tool == DT_SMUDGE ? draw_smudge_force
                    : draw_tool == DT_BLUR ? draw_blur_strength
                    : draw_tool == DT_DODGE ? draw_dodge_strength
                    : draw_tool == DT_SPONGE ? draw_sponge_flow : draw_burn_strength;
    strength = qBound(0.0, strength / 100.0, 1.0);
    qreal dab_opacity = 1.0;
    // the brush tip as an image: its alpha says how strongly each pixel is touched
    const QImage dab = BrushDab(DrawBrush(),
                                draw_pressure_size    ? PressureFactor() : 1.0,
                                draw_pressure_opacity ? PressureFactor() : 1.0,
                                &dab_opacity, &draw_dab_cache).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    // where the tip lands on the canvas, centred on this dab's point of the stroke
    const QRect rect(QPoint(qRound(canvas_px.x() - dab.width()/2.0), qRound(canvas_px.y() - dab.height()/2.0)),
                     dab.size());
    if(dab.isNull() || strength <= 0 || !rect.intersects(draw_canvas->rect()))
        return QRect();
    if(draw_tool == DT_BURN || draw_tool == DT_DODGE){
        const bool dodge = draw_tool == DT_DODGE;
        const double exposure = dodge ? strength : -strength;
        const int range = dodge ? draw_dodge_range : draw_burn_range;
        const QSize grid = draw_canvas->size();
        // the mask keeps each pixel's strongest coverage in the stroke; toning restarts from the press-time
        // canvas, so crossing a pixel ten times in one stroke still darkens (or lightens) it only once
        if(draw_tone_source.size() != grid || draw_tone_mask.size() != grid){
            draw_tone_source = draw_canvas->convertToFormat(QImage::Format_ARGB32_Premultiplied);
            draw_tone_mask = QImage(grid, QImage::Format_Grayscale8);
            draw_tone_mask.fill(0);
        }
        const QRect area = rect & draw_canvas->rect();
        const QImage source = draw_tone_source.copy(area);
        QImage region = draw_canvas->copy(area).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const int dx0 = area.left() - rect.left();
        const int dy0 = area.top() - rect.top();
        for(int y = 0; y < area.height(); y++){
            uchar *mask_line = draw_tone_mask.scanLine(area.top() + y) + area.left();
            const QRgb *dab_line = reinterpret_cast<const QRgb*>(dab.constScanLine(dy0 + y)) + dx0;
            const QRgb *src_line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
            QRgb *out_line = reinterpret_cast<QRgb*>(region.scanLine(y));
            for(int x = 0; x < area.width(); x++){
                const int cov = qBound(0, qRound(qAlpha(dab_line[x]) * dab_opacity), 255);
                const int cover = qMax(int(mask_line[x]), cov); // max, not sum
                if(cover <= 0)
                    continue;
                mask_line[x] = uchar(cover);
                const QRgb s = src_line[x];
                const QRgb toned = TonePixel(s, exposure, range); // the pixel at full effect
                // blend original and toned by the mask
                const int w = cover * 256 / 255; // 256 = all the way
                auto mix = [w](int a, int b){ return a + (b - a) * w / 256; };
                const int alpha = qAlpha(s);
                out_line[x] = qRgba(qMin(alpha, mix(qRed(s), qRed(toned))),
                                    qMin(alpha, mix(qGreen(s), qGreen(toned))),
                                    qMin(alpha, mix(qBlue(s), qBlue(toned))), alpha);
            }
        }
        QPainter p(draw_canvas);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(area.topLeft(), region);
        return area;
    }
    if(draw_tool == DT_SPONGE){
        // the key differs when anything but the last dab wrote the canvas (undo, another tool, a layer switch)
        if(draw_sponge_keep.isNull() || draw_sponge_key != draw_canvas->cacheKey() || draw_sponge_key_mode != draw_sponge_mode){
            draw_sponge_source = draw_canvas->convertToFormat(QImage::Format_ARGB32_Premultiplied);
            draw_sponge_keep = QImage(draw_canvas->size(), QImage::Format_Grayscale16);
            draw_sponge_keep.fill(0xffffu); // 1.0: nothing changed yet
            draw_sponge_key_mode = draw_sponge_mode;
        }
        const QRect area = rect & draw_canvas->rect();
        QImage region = draw_canvas->copy(area).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        // half weight for Saturate: a full dab doubles a faint saturation instead of maxing it out
        const double flow = strength * dab_opacity * (draw_sponge_mode == SPONGE_SATURATE ? 0.5 : 1.0);
        const int dx0 = area.left() - rect.left();
        const int dy0 = area.top() - rect.top();
        // keep = share of the original saturation still left per pixel: at Flow 50% one full dab leaves 0.5, two
        // 0.25, three 0.125. Saturate runs the same product and divides by it (SpongePixel())
        for(int y = 0; y < area.height(); y++){
            quint16 *keep = reinterpret_cast<quint16*>(draw_sponge_keep.scanLine(area.top() + y)) + area.left();
            const QRgb *cover = reinterpret_cast<const QRgb*>(dab.constScanLine(dy0 + y)) + dx0;
            const QRgb *source = reinterpret_cast<const QRgb*>(draw_sponge_source.constScanLine(area.top() + y)) + area.left();
            QRgb *out = reinterpret_cast<QRgb*>(region.scanLine(y));
            for(int x = 0; x < area.width(); x++){
                const double w = flow * qAlpha(cover[x]) / 255.0;
                if(w <= 0)
                    continue;
                keep[x] = quint16(keep[x] * (1.0 - w)); // truncated, so it always gets to 0
                // always from the snapshot, so nothing is lost to repeated 8-bit rounding
                out[x] = SpongePixel(source[x], keep[x] / 65535.0, draw_sponge_mode);
            }
        }
        QPainter p(draw_canvas);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(area.topLeft(), region);
        p.end();
        // remembered so the next dab can tell whether something else changed the canvas
        draw_sponge_key = draw_canvas->cacheKey();
        return area;
    }
    QImage region = draw_canvas->copy(rect).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage target;
    if(draw_tool == DT_SMUDGE){
        // like a finger with wet paint: the brush carries a small picture and blends it in where it is now
        if(draw_smudge_carry.isNull())
            draw_smudge_carry = region; // the stroke's first dab picks the paint up
        else if(draw_smudge_carry.size() != region.size()) // pressure or jitter resized the dab
            draw_smudge_carry = draw_smudge_carry.scaled(region.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                    .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        target = draw_smudge_carry;
    } else {
        // target = blurred copy of the area under the brush; each pull toward it blurs a bit more
        const double reach = qMax(1.0, qMax(dab.width(), dab.height()) / 8.0);
        // copy a wider area so edge pixels have real neighbours to average with, then cut the pad off
        const int pad = int(reach) + 2;
        QImage padded = draw_canvas->copy(rect.adjusted(-pad, -pad, pad, pad)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        BlurImage(padded, reach); // averages neighbours: two box blurs, close to a gaussian
        target = padded.copy(pad, pad, rect.width(), rect.height());
    }
    PullTowards(region, target, dab, strength * dab_opacity);
    if(draw_tool == DT_SMUDGE)
        draw_smudge_carry = region; // what the brush now holds
    // Source replaces the old pixels instead of painting over them: transparency can go down too
    QPainter p(draw_canvas);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(rect.topLeft(), region);
    return rect & draw_canvas->rect();
}

/// @details Every move starts again from the canvas as the press found it (draw_magnet_source) and
/// moves each pixel p within the radius R of the press c by drag * f(|p - c| / R), f = (1 - u^2)^2
/// (CoreFalloff(), the vector magnet's weight), drag = the cursor's move times the intensity. So the
/// pixel under the press follows the cursor, the farther ones less and none past R: holding still
/// changes nothing and nothing gathers into a point, however long the button is held.
/// It is drawn backward: output pixel q shows the source at q - drag * v, where v solves
/// v = f(|q - drag * v - c| / R) on 0..1 (one unknown, as every pixel moves along the drag). Past a
/// drag of about 0.65 R the map folds and v has several solutions: the largest is taken, so the
/// grabbed pixels stay on top of what they are pulled over.
/// ponytail: per-pixel root search on the GUI thread, about (2R + |drag|)^2 pixels per move; split
/// the rows over threads (like DeformImage()) if a big brush lags.
void MyView::MagnetDrag(const QPointF &scene)
{
    if(!draw_canvas || draw_magnet_source.isNull() || draw_magnet_radius <= 0)
        return;
    const double r = draw_magnet_radius;
    const QPointF c = draw_magnet_press;
    const QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    // drag = how far the cursor went since the press, times the intensity
    const QPointF drag = (draw_disp_inv.map(scene) + half - c) * (qBound(0, draw_magnet_strength, 100) / 100.0);
    // what this move can change: the reach at the press and where it went; the last move's pixels
    // outside it go back to the source
    const QRectF reach(c - QPointF(r, r), QSizeF(2*r, 2*r));
    const QRect area = (reach | reach.translated(drag)).toAlignedRect() & draw_canvas->rect();
    const QRect rect = area | draw_magnet_dirty;
    if(rect.isEmpty())
        return;
    QImage out = draw_magnet_source.copy(rect);
    const double drag_len2 = drag.x()*drag.x() + drag.y()*drag.y();
    // Pixels move by drag * weight (1 at the press, 0 at the radius). Pushing them forward would leave holes,
    // so for each output pixel find the source that lands on it: output - drag * v, v = the weight there.
    // miss() = f at the source point that v gives, minus v: 0 at the solution
    auto miss = [&](const QPointF &e, double v){
        const QPointF p = e - drag * v;
        return CoreFalloff(std::sqrt(p.x()*p.x() + p.y()*p.y()) / r, 0.0) - v;
    };
    constexpr int SCAN = 8, HALVINGS = 12;
    for(int y = area.top(); y <= area.bottom(); y++){
        QRgb *row = reinterpret_cast<QRgb*>(out.scanLine(y - rect.top()));
        for(int x = area.left(); x <= area.right(); x++){
            const QPointF e(x + 0.5 - c.x(), y + 0.5 - c.y()); // q - c
            // R or more from the segment c .. c + drag: no source point within reach lands here
            const double along = drag_len2 > 0 ? qBound(0.0, (e.x()*drag.x() + e.y()*drag.y()) / drag_len2, 1.0) : 0.0;
            const QPointF off = e - drag * along;
            if(off.x()*off.x() + off.y()*off.y() >= r*r)
                continue;
            // largest solution: try v = 1, 7/8, 6/8 ... until miss >= 0 (always so at v = 0), which leaves a
            // 1/8 wide interval holding the answer
            int i = 0;
            while(i < SCAN && miss(e, 1.0 - double(i) / SCAN) < 0)
                i++;
            double lo = 1.0 - double(i) / SCAN;             // miss >= 0
            double hi = i == 0 ? lo : lo + 1.0 / SCAN;     // miss < 0
            // cut the interval in half 12 times: far finer than a pixel needs
            for(int k = 0; i > 0 && k < HALVINGS; k++){
                const double mid = (lo + hi) / 2;
                if(miss(e, mid) >= 0)
                    lo = mid;
                else
                    hi = mid;
            }
            const double v = (lo + hi) / 2;
            // the source point falls between pixels: blend the 4 nearest
            row[x - rect.left()] = SampleBilinear(draw_magnet_source, x + 0.5 - drag.x() * v, y + 0.5 - drag.y() * v);
        }
    }
    QPainter p(draw_canvas);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(rect.topLeft(), out);
    p.end();
    draw_magnet_dirty = area; // changed now, so the next move can restore it from the source
    // repaint only the touched part, as PaintStrokeSegment() does
    if(draw_target && draw_target->view){
        const QTransform pix_to_scene = QTransform::fromTranslate(-half.x(), -half.y()) * draw_disp;
        draw_target->view->update(pix_to_scene.mapRect(QRectF(rect)).adjusted(-2, -2, 2, 2));
    }
}

/// @details Stamps the brush along a scene-space segment, spaced by draw_brush_spacing (a
/// percentage of the current, pressure-adjusted stamp diameter) so a fast drag still lays
/// down a continuous line rather than visibly separate dabs. Scene points map to canvas
/// pixels through draw_disp_inv (the inverse of the same transform paint() uses), so painting
/// happens in the stick's rotated frame: what you draw on screen lands where the cursor is,
/// and is stored already rotated with the stick. Then repaints the view.
///
/// The pitch is measured along the WHOLE stroke, not per segment: draw_dab_carry remembers how
/// far the cursor travelled past the last dab, so the leftover is consumed by the next segment.
/// Without it every mouse-move stamped a dab at its own start point (moves are only a few pixels
/// apart), which silently capped the effective spacing at "one dab per event" — a spacing above
/// ~100% looked identical to a much lower one.
void MyView::PaintStrokeSegment(const QPointF &from_scene, const QPointF &to_scene)
{
    if(!draw_canvas)
        return;
    QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    QPointF a = draw_disp_inv.map(from_scene) + half;
    QPointF b = draw_disp_inv.map(to_scene)   + half;
    double dist = QLineF(a, b).length();
    double size_factor = draw_pressure_size ? PressureFactor() : 1.0;
    // spacing tracks the actual (pressured) dab size, scaled by the user's spacing percentage
    double spacing = qMax(1.0, draw_brush_size * size_factor * (draw_brush_spacing / 100.0));
    // smudge, blur, burn, dodge and sponge read the canvas under each dab and write it back themselves
    // (FilterDab()), so they cannot share a painter open on the canvas
    const bool filter = draw_tool == DT_SMUDGE || draw_tool == DT_BLUR || draw_tool == DT_BURN
                     || draw_tool == DT_DODGE || draw_tool == DT_SPONGE;
    QRect dirty; // canvas pixels the dabs of this segment touched
    {
        QPainter p; // brush and eraser: one painter for the whole segment, not one per dab
        if(!filter){
            p.begin(draw_canvas);
            if(draw_eraser)
                p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
        }
        auto dab = [&](const QPointF &at){ return filter ? FilterDab(at) : StampBrush(p, at); };
        if(dist <= 0.0){
            dirty = dab(a); // stroke start (single click): first dab, the run restarts from here
            draw_dab_carry = 0.0;
        } else {
            for(double d = spacing - draw_dab_carry; d <= dist; d += spacing)
                dirty |= dab(a + (b - a) * (d / dist));
            draw_dab_carry = fmod(draw_dab_carry + dist, spacing);
        }
    }
    // only the touched part is repainted: the canvas covers the whole viewport, and repainting
    // all of it (plus every item and layer effect under it) on each mouse move made the stroke lag.
    // No Refresh(): the canvas geometry is fixed from EnterDrawMode() to ExitDrawMode()
    if(!dirty.isEmpty() && draw_target && draw_target->view){
        const QTransform pix_to_scene = QTransform::fromTranslate(-half.x(), -half.y()) * draw_disp;
        draw_target->view->update(pix_to_scene.mapRect(QRectF(dirty)).adjusted(-2, -2, 2, 2));
    }
}

/// @details Session-local undo push: drops any redo tail, then snapshots the layer stack. This
/// chain lives only while draw_mode is active and never touches undo_stack (spec).
///
/// The stack is copy-on-write and the layers other than the active one are already cut to their
/// own pixels (LoadDrawCanvas()), so they cost nothing per entry. The active layer is the whole
/// canvas, a square the size of the viewport's diagonal (about 19 MB at 1080p): the entry keeps it
/// cut to its painted pixels instead (StickData::CropFreehandLayer()), and a step that did not touch
/// the canvas (rename, visibility, mask, depth) reuses the previous entry's cut. Capped at
/// MAXDRAWUNDO all the same; the oldest snapshot goes first.
///
/// ponytail: an entry costs the active layer's whole painted box per stroke, and each push scans
/// the canvas once (a few ms at 1080p); patches of each stroke's changed rectangle would cost
/// less, but would trust every canvas-writing path to report its rectangle.
void MyView::PushDrawUndo()
{
    if(!draw_canvas || !draw_target)
        return;
    SyncDrawCanvas();
    while(draw_undo.count() > draw_undo_idx + 1)
        draw_undo.removeLast();
    DrawUndoState state{ draw_target->freehand_layers, draw_layer, draw_target->vector_depth_enabled };
    if(draw_layer >= 0 && draw_layer < state.layers.size()){
        FreehandLayer &active = state.layers[draw_layer]; // detaches the entry's list, not the stick's
        const bool unchanged = !draw_undo.isEmpty() && draw_last_push_key == draw_layer_canvas.cacheKey();
        if(unchanged){
            // same canvas buffer as at the last push: same pixels, so that entry's cut is this one
            const DrawUndoState &previous = draw_undo.last();
            active.image = previous.layers.at(previous.layer).image;
            active.origin = previous.layers.at(previous.layer).origin;
        } else {
            StickData::CropFreehandLayer(active);
        }
    }
    draw_last_push_key = draw_layer_canvas.cacheKey();
    draw_undo.append(state);
    while(draw_undo.count() > MAXDRAWUNDO)
        draw_undo.removeFirst(); // when dropping from the head the current index shifts along with the list
    draw_undo_idx = draw_undo.count() - 1;
    emit FreehandLayersChanged(); // the panel's thumbnails follow the strokes
}

/// @details The list's own element is assigned, so the list detaches from any clone sharing it
/// (an undo snapshot, a render clone) and only this stick sees the new pixels. The canvas is the
/// whole grid, so the active layer's origin is 0.
void MyView::SyncDrawCanvas()
{
    if(!draw_target || draw_layer < 0 || draw_layer >= draw_target->freehand_layers.size())
        return;
    FreehandLayer &active = draw_target->freehand_layers[draw_layer];
    active.image = draw_layer_canvas;
    active.origin = QPoint();
}

/// @details The record's active layer becomes the expanded canvas too (shared, no copy), so the
/// record and the canvas agree until the next stroke. A non-active layer that still covers the whole
/// canvas (the previous active one) is cut back first; one painted edge to edge is recognized by its
/// borders and kept without a scan. The canvas is replaced, so a burn/dodge stroke in progress (Ctrl+Z
/// with the button down) drops its press-time snapshot, which would paint the old pixels back; its
/// next dab takes a new one.
void MyView::LoadDrawCanvas()
{
    if(!draw_target || draw_target->freehand_layers.isEmpty())
        return;
    QList<FreehandLayer> &layers = draw_target->freehand_layers;
    draw_layer = qBound(0, draw_layer, int(layers.size()) - 1);
    const QSize grid = draw_target->freehand_grid; // the canvas size, fixed for the session
    for(int i = 0; i < layers.size(); i++){
        const FreehandLayer &layer = layers.at(i);
        if(i != draw_layer && layer.origin.isNull() && layer.image.size() == grid)
            StickData::CropFreehandLayer(layers[i]);
    }
    FreehandLayer &active = layers[draw_layer];
    if(!(active.origin.isNull() && active.image.size() == grid) && !grid.isEmpty()){
        QImage canvas(grid, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        if(!active.image.isNull()){
            QPainter p(&canvas);
            p.drawImage(active.origin, active.image);
        }
        active.image = canvas;
        active.origin = QPoint();
    }
    draw_layer_canvas = active.image;
    draw_tone_source = QImage();
    draw_tone_mask = QImage();
}

/// @details The composite is rebuilt from the record, which holds the canvas as of the last stroke
/// (every stroke pushes an undo step, which syncs). With a lifted float the canvas has a hole the
/// layer does not: the layer is kept as it is, so the record shows the pixels where they were before
/// the uncommitted move.
void MyView::FlushDrawSession()
{
    if(!draw_mode || !draw_target)
        return;
    if(!draw_float_active)
        SyncDrawCanvas();
    draw_target->RebuildFreehandComposite();
}

/// @details The float belongs to the layer it was lifted from, so it is committed (one undo step)
/// before the switch; the selection outline stays and now selects on the new layer.
void MyView::SetDrawLayer(int index)
{
    if(!draw_mode || !draw_target || index < 0 || index >= draw_target->freehand_layers.size()
            || index == draw_layer)
        return;
    CommitPixelFloat();
    SyncDrawCanvas();
    draw_layer = index;
    LoadDrawCanvas();
}

/// @details A layer list restored from a step can hold other layers, at other depths: Refresh(0)
/// re-syncs the depth items (SyncShapeLayers()) and the panel rebuilds from the signal.
void MyView::RestoreDrawState(const DrawUndoState &state)
{
    draw_target->freehand_layers = state.layers;
    draw_target->vector_depth_enabled = state.depth_enabled;
    draw_layer = state.layer;
    LoadDrawCanvas();
    if(draw_target->view){
        draw_target->view->Refresh(0);
        draw_target->view->update();
    }
    emit FreehandLayersChanged();
}

// ===== Freehand layers (draw-mode panel) ==============================================
// Every edit runs inside draw mode, between BeginLayerEdit() and EndLayerEdit(), and is one step
// of the draw-local undo chain (the session itself is one global undo step). Layers are values
// sharing one pixel grid. The rules are the vector shapes' and so is the code: the mask helpers
// of vectorshape.h are templates over the layer type, and the two static helpers below serve
// the vector ops further down too.

/// @brief The scene mirror about @p centre: left/right when @p horizontal, top/bottom otherwise.
/// Shared by the vector shape and freehand layer flips, which conjugate it into their own frames.
static QTransform ScreenMirror(const QPointF &centre, bool horizontal)
{
    return QTransform::fromTranslate(-centre.x(), -centre.y())
            * QTransform::fromScale(horizontal ? -1 : 1, horizontal ? 1 : -1)
            * QTransform::fromTranslate(centre.x(), centre.y());
}

/// @brief A per-shape/per-layer depth as the offset from the stick's @p z that is stored: clamped
/// to MINDEPTH..MAXDEPTH, and 0 when closer to z than the spin box's two decimals can say (z is
/// often float-rounded, such as 1.0099999), so typing the stick's own depth means "the stick's plane".
static double DepthOffset(double depth, double z)
{
    const double offset = qBound(double(MINDEPTH), depth, double(MAXDEPTH)) - z;
    return qAbs(offset) < 0.005 ? 0 : offset;
}

bool MyView::BeginLayerEdit()
{
    if(!draw_mode || !draw_target || !draw_canvas || draw_target->freehand_layers.isEmpty())
        return false;
    CommitPixelFloat(); // a float belongs to the layer it was lifted from
    SyncDrawCanvas();
    return true;
}

void MyView::EndLayerEdit()
{
    LoadDrawCanvas();
    PushDrawUndo(); // also announces FreehandLayersChanged
    if(draw_target->view){
        draw_target->view->Refresh(0); // re-syncs the per-layer depth items
        draw_target->view->update();
    }
}

/// @details Appended and then moved, so the masks of the layers above keep naming theirs. The new
/// layer is empty (a null image, no allocation); it becomes active, so EndLayerEdit() gives it the
/// working canvas.
bool MyView::AddFreehandLayer()
{
    if(!BeginLayerEdit())
        return false;
    QList<FreehandLayer> &layers = draw_target->freehand_layers;
    FreehandLayer layer;
    int n = layers.size() + 1;
    auto taken = [&layers](const QString &name){
        for(const FreehandLayer &l : layers)
            if(l.name == name)
                return true;
        return false;
    };
    while(taken(tr("Layer %1").arg(n)))
        n++;
    layer.name = tr("Layer %1").arg(n);
    layers.append(layer);
    ReorderVectorShape(layers, layers.size() - 1, draw_layer + 1);
    draw_layer++;
    EndLayerEdit();
    return true;
}

/// @details From the highest index down, so earlier removals do not shift later ones. A layer
/// masked by a deleted one is left unmasked. The active layer follows its own layer when a layer
/// below it goes; when it is the one deleted, the layer that took its place (or the new top) is.
bool MyView::DeleteFreehandLayers(QList<int> indices)
{
    if(!draw_mode || !draw_target)
        return false;
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    QList<int> valid;
    for(int idx : indices)
        if(idx >= 0 && idx < draw_target->freehand_layers.size())
            valid << idx;
    if(valid.isEmpty() || draw_target->freehand_layers.size() < 2 || !BeginLayerEdit())
        return false;
    QList<FreehandLayer> &layers = draw_target->freehand_layers;
    for(int idx : valid){
        if(layers.size() < 2)
            break; // a freehand keeps at least one layer
        RemoveVectorShape(layers, idx);
        if(idx < draw_layer)
            draw_layer--;
    }
    EndLayerEdit(); // LoadDrawCanvas() clamps draw_layer
    return true;
}

bool MyView::MoveFreehandLayer(int index, int delta)
{
    if(!draw_mode || !draw_target || index < 0 || index >= draw_target->freehand_layers.size())
        return false;
    const int target = qBound(0, index + delta, int(draw_target->freehand_layers.size()) - 1);
    if(target == index || !BeginLayerEdit())
        return false;
    ReorderVectorShape(draw_target->freehand_layers, index, target);
    // the active layer follows its layer, by the rule the masks follow theirs
    if(draw_layer == index)
        draw_layer = target;
    else if(index < target && draw_layer > index && draw_layer <= target)
        draw_layer--;
    else if(index > target && draw_layer >= target && draw_layer < index)
        draw_layer++;
    EndLayerEdit();
    return true;
}

void MyView::SetFreehandLayerVisible(int index, bool visible)
{
    if(!draw_mode || !draw_target || index < 0 || index >= draw_target->freehand_layers.size()
            || draw_target->freehand_layers[index].visible == visible || !BeginLayerEdit())
        return;
    draw_target->freehand_layers[index].visible = visible;
    EndLayerEdit();
}

void MyView::RenameFreehandLayer(int index, const QString &name)
{
    if(!draw_mode || !draw_target || index < 0 || index >= draw_target->freehand_layers.size()
            || draw_target->freehand_layers[index].name == name || !BeginLayerEdit())
        return;
    draw_target->freehand_layers[index].name = name;
    EndLayerEdit();
}

/// @brief Redraws @p layer through @p to_canvas (its own pixel -> canvas pixel), keeping only the
///        part that lands on a @p canvas_size canvas: just that footprint is allocated, and the
///        origin says where it sits. An empty layer, or one landing wholly off the canvas, ends empty.
/// @details Shared by EnterDrawMode()'s bake, the layer flips and the layer paste, which used to
/// allocate a whole canvas per layer.
static void RedrawFreehandLayer(FreehandLayer &layer, const QTransform &to_canvas, const QSize &canvas_size)
{
    if(layer.image.isNull()){
        layer.origin = QPoint();
        return;
    }
    const QRect footprint = to_canvas.mapRect(QRectF(QPointF(0, 0), QSizeF(layer.image.size()))).toAlignedRect()
                          & QRect(QPoint(0, 0), canvas_size);
    if(footprint.isEmpty()){
        layer.image = QImage();
        layer.origin = QPoint();
        return;
    }
    QImage redrawn(footprint.size(), QImage::Format_ARGB32_Premultiplied);
    redrawn.fill(Qt::transparent);
    QPainter p(&redrawn);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setTransform(to_canvas * QTransform::fromTranslate(-footprint.x(), -footprint.y()));
    p.drawImage(0, 0, layer.image);
    p.end();
    layer.image = redrawn;
    layer.origin = footprint.topLeft();
}

/// @details The mirror is built in the scene, so "horizontal" is the screen's whatever the canvas's
/// rotation, and conjugated into canvas pixels through draw_disp (FlipVectorShapes()'s rule, with
/// pixels in place of anchors). The pixels are resampled unless the canvas is upright.
/// ponytail: pixels mirrored past the canvas edge are lost; the canvas covers the viewport, so
/// that needs a drawing that reaches the edge of the screen.
bool MyView::FlipFreehandLayers(const QList<int> &indices, bool horizontal)
{
    if(!BeginLayerEdit())
        return false;
    QList<FreehandLayer> &layers = draw_target->freehand_layers;
    const QSize size = draw_target->freehand_grid; // the canvas
    const QTransform pix_to_scene = QTransform::fromTranslate(-size.width()/2.0, -size.height()/2.0) * draw_disp;
    QRectF box;
    QList<int> valid;
    for(int idx : indices)
        if(idx >= 0 && idx < layers.size() && !valid.contains(idx)){
            valid << idx;
            const QRect painted = OpaqueBounds(layers.at(idx).image).translated(layers.at(idx).origin);
            if(!painted.isEmpty())
                box |= pix_to_scene.mapRect(QRectF(painted.adjusted(0, 0, 1, 1)));
        }
    if(box.isEmpty())
        return false;
    const QTransform in_pixels = pix_to_scene * ScreenMirror(box.center(), horizontal) * pix_to_scene.inverted();
    for(int idx : valid){
        FreehandLayer &layer = layers[idx];
        RedrawFreehandLayer(layer, QTransform::fromTranslate(layer.origin.x(), layer.origin.y()) * in_pixels, size);
    }
    EndLayerEdit();
    return true;
}

/// @details CopyVectorShapes()'s rules: the copy goes with the transform that put its grid in the
/// scene (one for all), so a paste can put the pixels back where they were painted on any freehand;
/// a mask is kept only when its layer is copied too (KeepCopiedMasks()). A lifted pixel float is
/// committed first, or the copy would hold the hole it left. Each copied layer keeps only its own
/// pixels (its origin says where they were), so the clipboard never holds a whole canvas.
int MyView::CopyFreehandLayers(QList<int> indices)
{
    if(!draw_mode || !draw_target || draw_target->freehand_layers.isEmpty())
        return 0;
    CommitPixelFloat();
    SyncDrawCanvas();
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    const QList<FreehandLayer> &layers = draw_target->freehand_layers;
    QList<FreehandLayer> copied;
    QList<int> sources;
    for(int idx : indices)
        if(idx >= 0 && idx < layers.size()){
            copied << layers[idx];
            sources << idx;
        }
    if(copied.isEmpty())
        return 0; // nothing selected: the previous copy stays
    KeepCopiedMasks(copied, sources);
    for(FreehandLayer &layer : copied)
        StickData::CropFreehandLayer(layer);
    const QSize size = draw_target->freehand_grid;
    freehand_clipboard = copied;
    freehand_clip_to_scene = QTransform::fromTranslate(-size.width()/2.0, -size.height()/2.0) * draw_disp;
    return copied.size();
}

/// @details PasteVectorShapes()'s rules: redrawn through the clipboard's grid->scene transform and
/// this canvas's scene->pixel one, on top, in copied order, buffer masks offset onto the pasted block.
/// Each pasted layer allocates only where it lands (RedrawFreehandLayer()).
QString MyView::PasteFreehandLayers()
{
    if(freehand_clipboard.isEmpty())
        return tr("No layer has been copied yet.");
    if(!BeginLayerEdit())
        return tr("Edit a freehand drawing to paste the layers into.");
    QList<FreehandLayer> &layers = draw_target->freehand_layers;
    const QSize size = draw_target->freehand_grid; // the canvas
    const QTransform to_pixels = freehand_clip_to_scene * draw_disp_inv
            * QTransform::fromTranslate(size.width()/2.0, size.height()/2.0);
    const int first = layers.size();
    for(FreehandLayer layer : freehand_clipboard){
        RedrawFreehandLayer(layer, QTransform::fromTranslate(layer.origin.x(), layer.origin.y()) * to_pixels, size);
        if(layer.mask >= 0)
            layer.mask += first;
        layers << layer;
    }
    draw_layer = layers.size() - 1;
    EndLayerEdit();
    return QString();
}

/// @details The loop check lives here, where every caller goes through it (SetVectorShapeMask()).
bool MyView::SetFreehandLayerMask(int index, int mask, bool inverted)
{
    if(!draw_mode || !draw_target || !MaskChangeAllowed(draw_target->freehand_layers, index, mask, inverted)
            || !BeginLayerEdit())
        return false;
    draw_target->freehand_layers[index].mask = mask;
    draw_target->freehand_layers[index].mask_inverted = inverted;
    EndLayerEdit();
    return true;
}

/// @details The depth items follow from EndLayerEdit()'s Refresh(0) (SyncShapeLayers()).
/// ponytail: no Frame::Refresh() here (draw mode is on), so a new depth item tying with another
/// stick's depth stacks last in the scene until the next frame refresh.
void MyView::SetFreehandDepthEnabled(bool enabled)
{
    if(!draw_mode || !draw_target || draw_target->vector_depth_enabled == enabled || !BeginLayerEdit())
        return;
    draw_target->vector_depth_enabled = enabled;
    EndLayerEdit();
}

/// @details Stored as an offset from the stick's z, snapped to 0 under 0.005 (SetVectorShapeDepth()'s rule).
void MyView::SetFreehandLayerDepth(const QList<int> &indices, double depth)
{
    if(indices.isEmpty() || !BeginLayerEdit())
        return;
    const double offset = DepthOffset(depth, draw_target->z);
    for(int idx : indices)
        if(idx >= 0 && idx < draw_target->freehand_layers.size())
            draw_target->freehand_layers[idx].depth_offset = offset;
    EndLayerEdit();
}

void MyView::ResetFreehandLayerDepths()
{
    if(!draw_mode || !draw_target)
        return;
    bool any_offset = false;
    for(const FreehandLayer &layer : draw_target->freehand_layers)
        any_offset = any_offset || layer.depth_offset != 0;
    if(!any_offset || !BeginLayerEdit())
        return; // nothing to restore: no empty undo step
    for(FreehandLayer &layer : draw_target->freehand_layers)
        layer.depth_offset = 0;
    EndLayerEdit();
}

/// @details Painted like a stick would be, with the Style column's paint: the fill (my_brush) and
/// the border (my_pen), or the brush border (my_stroke_brush) stamped along the outline when one is
/// set. The fill and pen go through the scene -> canvas map (the same one PaintStrokeSegment() uses),
/// so a gradient or a pen width keeps its scene meaning. A stamped border walks the outline already
/// in canvas pixels, as StickGraphicsItem::StrokeWithBrush() does, so the dabs are not turned with
/// the canvas. The box is upright in the scene.
/// ponytail: a texture fill is painted 1:1 (not through TextureBrush()'s scaling).
void MyView::StrokeDrawShape(const QRectF &box, bool ellipse)
{
    if(!draw_canvas || box.isEmpty())
        return;
    QPainterPath path;
    if(ellipse)
        path.addEllipse(box);
    else
        path.addRect(box);
    const QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    const QTransform to_canvas = draw_disp_inv * QTransform::fromTranslate(half.x(), half.y());
    QPainter p(draw_canvas);
    p.setRenderHint(QPainter::Antialiasing);
    p.setTransform(to_canvas);
    p.fillPath(path, my_brush);
    if(my_pen.style() != Qt::NoPen && my_pen.widthF() > 0){ // width 0 would be a 1 px cosmetic line
        if(my_stroke_brush.stamp.isNull()){
            p.strokePath(path, my_pen);
        } else {
            p.resetTransform();
            StampAlongPath(&p, to_canvas.map(path), StrokeBrushFor(my_stroke_brush, my_pen));
        }
    }
    p.end();
    PushDrawUndo();
    if(draw_target && draw_target->view){
        draw_target->view->Refresh(0);
        draw_target->view->update();
    }
}

/**
 * @brief Steps the draw-session-local (image-snapshot) undo chain back by one stroke.
 * @details Restores the canvas from draw_undo[] and repaints the stick. Reached only through
 * Undo() in draw mode; it never touches undo_stack. No-op at the oldest snapshot.
 */
void MyView::DrawStrokeUndo()
{
    if(!draw_canvas || draw_undo_idx <= 0)
        return;
    draw_undo_idx--;
    RestoreDrawState(draw_undo[draw_undo_idx]);
}

/**
 * @brief Steps the draw-session-local undo chain forward by one stroke.
 * @details Counterpart of DrawStrokeUndo(), reached through Redo() in draw mode. No-op once the
 * newest snapshot is current (PushDrawUndo() drops the redo tail on every new stroke).
 */
void MyView::DrawStrokeRedo()
{
    if(!draw_canvas || draw_undo_idx + 1 >= draw_undo.count())
        return;
    draw_undo_idx++;
    RestoreDrawState(draw_undo[draw_undo_idx]);
}

/// @details In draw mode the toolbar Undo/Redo buttons and the Ctrl+Z/Y shortcuts drive
/// the session-local stroke chain (the freehand image state only); outside draw mode they
/// drive the global frame undo_stack. Routing both triggers here keeps them consistent.
void MyView::Undo()
{
    if(draw_mode){ CommitPixelFloat(); DrawStrokeUndo(); } // commit any transformation in progress
    else          undo_stack->undo();
}

/**
 * @brief Redo entry point for every UI trigger (toolbar button, Ctrl+Y).
 * @details Mirror of Undo(): in draw mode it commits a floating pixel selection and steps the
 * stroke chain, otherwise it redoes on the global undo_stack.
 */
void MyView::Redo()
{
    if(draw_mode){ CommitPixelFloat(); DrawStrokeRedo(); }
    else          undo_stack->redo();
}

/**
 * @details Bakes the stick's current appearance (offset/scale/rotation and its local Stick
 * Transform) into a fresh D x D canvas grid — the spec's "collapse changes into pixels the
 * moment draw mode is entered". Each layer is redrawn into its own footprint on that grid
 * (RedrawFreehandLayer()), and the morph rig is re-gridded with the same bake; only the active
 * layer becomes the full working canvas (LoadDrawCanvas()), and stick_img is the rebuilt
 * composite. The global and inherited transforms are not baked: the canvas is painted through
 * them (draw_branch, part of draw_disp). The grid is displayed in the stick's own rotated frame
 * (img_angle = the line angle) covering the viewport. Because painting then
 * happens in that frame, the drawing is born at the stick's position/rotation and needs no
 * re-rotation on exit. Handles are hidden, the draw panel is shown with the brush selected,
 * and the draw-local undo is seeded. take_undo pushes one frame-undo snapshot so the whole
 * session is a single global-undo step; the freshly-created path passes false (DrawCmd
 * already snapshotted).
 */
void MyView::EnterDrawMode(StickData *stick, bool take_undo)
{
    if(!stick)
        return;
    if(draw_mode)
        ExitDrawMode();
    ExitVectorMode(); // a morph tool ends here: draw mode paints the rest drawing
    if(take_undo)
        StoreUndo();

    draw_target = stick;
    draw_orig_line = stick->my_line; // the 2-click skeleton: origin (p1) and the stick's rotation
    if(draw_orig_line.length() < 1.0) // the 2 clicks coincided: give it a fake length/rotation
        draw_orig_line = QLineF(draw_orig_line.p1(), draw_orig_line.p1() + QPointF(0, 100));

    // Display rotation = the stick's own line angle (same convention IMAGE sticks use: img_angle
    // follows the stick's direction). The canvas lives and paints in this already-rotated frame,
    // so the drawing is born at the stick's position+rotation directly — no re-rotation is needed
    // on exit — and it keeps rotating with the stick from then on.
    double theta = -atan2(draw_orig_line.dx(), draw_orig_line.dy()) * 180.0 / M_PI;
    double len = draw_orig_line.length();
    QPointF p1 = draw_orig_line.p1();
    draw_theta = theta;

    // The stick's CURRENT on-screen appearance (needed to re-open an existing drawing for
    // editing) is captured here, before anything below overwrites the stick's own transform.
    // A drawing from before layers existed (or one made just now) becomes its one layer first.
    // The composite has the grid's size, so one painted size and one transform place every layer,
    // each at its own origin on the grid.
    stick->EnsureFreehandLayers();
    const QSize old_grid = stick->FreehandGrid();
    QSizeF old_size;
    QTransform old_disp; // old appearance's centred local pixel -> scene transform
    if(stick->view && stick->stick_img && !stick->stick_img->isNull()){
        old_size = stick->view->CalcImgSize();
        old_disp = stick->ShapeFrame(); // spine + Stick Transform, as in paint()
        old_disp.rotate(stick->img_angle_offset);
        old_disp.translate(stick->img_offset.x(), stick->img_offset.y());
    }

    // The spine the session paints on, set now because the global transforms are measured on it.
    // Those (the stick's own global and its ancestors') cannot be baked into the pixels like the
    // local one below: they move the children too, and the ancestors' belong to the ancestors.
    // So the canvas is painted THROUGH them, and draw_disp includes them.
    stick->my_line = draw_orig_line;
    stick->img_angle = theta;
    draw_branch = stick->GlobalInScene() * stick->InheritedTransform();

    draw_region = mapToScene(viewport()->rect()).boundingRect();
    // the visible viewport as seen from before the global transforms: what the canvas must cover
    const QRectF covered = draw_branch.inverted().mapRect(draw_region);
    QPointF vc = covered.center(); // viewport centre, in pre-global scene coordinates
    // Make the canvas a SQUARE whose side is the viewport's diagonal: at that size, no matter
    // what angle it's rotated to (see theta above), it still covers the entire visible viewport.
    // Its PIXELS are counted on the viewport as it is, and draw_px_scale stick units per pixel
    // stretch it over the covered region instead: sized in stick units, a global scale-down
    // multiplied the pixel count (16x at 0.25, i.e. 38 MB instead of 2 per canvas, and draw
    // mode keeps up to MAXDRAWUNDO of them). Exactly 1 without global transforms.
    const qreal viewport_diagonal = hypot(draw_region.width(), draw_region.height());
    int D = int(ceil(viewport_diagonal));
    if(D < 1) D = 1;
    draw_px_scale = viewport_diagonal > 0
                  ? hypot(covered.width(), covered.height()) / viewport_diagonal : 1.0;

    // Solve for the img_offset that puts the canvas's CENTRE on the viewport's centre, in
    // pre-global coordinates: paint() computes pre = p1 + R(theta)*(img_offset + k*(pixel - D/2)),
    // k = draw_px_scale, and draw_branch then maps pre to the scene (draw_disp = disp * draw_branch).
    // At the canvas centre pixel (D/2), that reduces to vc = p1 + R(theta)*img_offset, so
    // img_offset = R(-theta)*(vc - p1) — R(-theta), the inverse rotation, is what
    // QTransform::inverted() below builds and applies.
    QTransform rot; rot.rotate(theta);
    QPointF img_offset = rot.inverted().map(vc - p1);

    // The canvas's display transform, built to be IDENTICAL to what paint() uses later:
    // scene = draw_disp.map(pixel - D/2)
    QTransform disp;
    disp.translate(p1.x(), p1.y());
    disp.rotate(theta);
    disp.translate(img_offset.x(), img_offset.y());
    disp.scale(draw_px_scale, draw_px_scale);
    draw_disp = disp * draw_branch;
    draw_disp_inv = draw_disp.inverted();

    // Bake each layer's old appearance (positioned in SCENE space by old_disp) onto the new canvas
    // grid, allocating only the layer's footprint there (RedrawFreehandLayer()). The QTransform
    // stages are chained with operator* into one matrix — for `A * B`, a point is mapped by A first,
    // then B, so reading left-to-right below IS the pipeline order:
    //   layer pixel -> old grid pixel (its origin) -> scaled to the painted size (CalcImg()'s
    //   scaling) -> centred on the painted image's middle -> placed in the scene (old_disp) -> back
    //   into the new canvas's centred pixel space (draw_disp_inv, the exact inverse of draw_disp
    //   above) -> shifted from centred to the canvas's raw top-left addressing.
    const QSize canvas_size(D, D);
    for(FreehandLayer &layer : stick->freehand_layers){
        if(old_size.isEmpty() || old_grid.isEmpty()){
            layer.image = QImage(); // nothing on screen to bake: empty until painted
            layer.origin = QPoint();
            continue;
        }
        const QTransform bake =
              QTransform::fromTranslate(layer.origin.x(), layer.origin.y())
            * QTransform::fromScale(old_size.width() / old_grid.width(), old_size.height() / old_grid.height())
            * QTransform::fromTranslate(-old_size.width()/2.0, -old_size.height()/2.0)
            * old_disp
            * draw_disp_inv
            * QTransform::fromTranslate(D/2.0, D/2.0);
        RedrawFreehandLayer(layer, bake, canvas_size);
    }
    if(!old_size.isEmpty() && !old_grid.isEmpty()){
        // the rig is on the grid too: it takes the layers' bake (without a layer's origin), its
        // influence radii scaled with the pixels
        const QTransform regrid =
              QTransform::fromScale(old_size.width() / old_grid.width(), old_size.height() / old_grid.height())
            * QTransform::fromTranslate(-old_size.width()/2.0, -old_size.height()/2.0)
            * old_disp
            * draw_disp_inv
            * QTransform::fromTranslate(D/2.0, D/2.0);
        const double k = std::sqrt(std::abs(regrid.determinant()));
        for(MorphVertex &v : stick->morph_vertices){
            v.rest = regrid.map(v.rest);
            v.pos = regrid.map(v.pos);
            v.size *= k;
        }
    }
    stick->freehand_grid = canvas_size;
    draw_layer = stick->freehand_layers.size() - 1; // the top layer; the panel can pick another
    LoadDrawCanvas(); // the active layer becomes the whole canvas; the others keep their footprints
    draw_canvas = &draw_layer_canvas;
    // the composite only has to have the canvas size during the session (CalcImgSize()): paint()
    // draws the layers, and the working canvas for the active one. Built after LoadDrawCanvas(), so
    // a lone layer shares the canvas instead of costing a second one
    stick->RebuildFreehandComposite();

    // the stick stays in its real frame (2-click skeleton); the DxD canvas covers the
    // viewport rotated by theta and centred on vc
    stick->img_angle_offset = 0;
    stick->img_offset = img_offset;
    stick->img_w_scale = float(D * draw_px_scale / len); // CalcImg: the DxD canvas at draw_px_scale units per pixel
    stick->img_h_scale = float(D * draw_px_scale / len);
    // the local transform has just been baked into the pixels (old_disp); the global ones haven't (above)
    stick->local_xf = StickXf();

    if(stick->view){
        stick->view->stick_handle[0]->hide();
        stick->view->stick_handle[1]->hide();
        stick->view->Refresh(0);
        stick->view->update();
    }
    draw_undo.clear();
    draw_undo_idx = -1;
    PushDrawUndo(); // initial state of the session
    draw_stroking = false;
    draw_eraser = false; // brush selected on entry (spec)
    draw_tool = DT_BRUSH;
    draw_selection = QRegion(); draw_sel_bounds = QRect(); // no pixel selection on entry
    draw_float_active = false; draw_float = QImage(); draw_sel_gesture = 0;
    draw_sel_t = QPointF(); draw_sel_r = 0; draw_sel_sx = draw_sel_sy = 1;
    draw_mode = true;
    // show the draw mode panel right away and make it the active tab (spec)
    my_animation->UpdateTab(StickData::FREEHAND);
    // the fill style picks the brush's paint (colour or pattern): a stick just turned FREEHAND
    // (DrawCmd()) was last synced by UpdateSliders() as a LINE, which greys the combo out
    if(fill_type_combo)
        fill_type_combo->setEnabled(true);
    if(my_tab_widget && advanced_draw_tab)
        my_tab_widget->setCurrentWidget(advanced_draw_tab);
    emit DrawModeChanged(true);
}

/**
 * @details Cuts every layer to its own painted pixels (spec: "bbox optimized to actual drawing
 * size"; StickData::CropFreehandLayers()) and re-anchors the result on the stick's own skeleton at the stick's
 * rotation (the drawing was painted in that frame, so no re-rotation is needed), then
 * discards the session's undo chain. When nothing was painted the canvas is left a 1x1
 * transparent placeholder
 * (ponytail: keep an invisible degenerate stick rather than tear down a possibly-master
 * stick and its figure; the user can delete it normally). Safe when not in draw mode.
 */
void MyView::ExitDrawMode()
{
    // every place that ends a drawing session (frame/layer changes, file operations, paste,
    // inbetweens...) must end a vector session as well: one call covers them all
    ExitVectorMode();
    if(!draw_mode)
        return;
    DiscardPixelSelection(); // a floating pixel selection is baked into the canvas before cropping
    SyncDrawCanvas();        // the working canvas back into its layer, before draw_target goes
    StickData *stick = draw_target;
    QImage *canvas = draw_canvas;
    // Clear all draw-mode state BEFORE any callback below runs, so a reentrant SetTool()/
    // ExitDrawMode() call (e.g. triggered by emit DrawModeChanged() further down) sees
    // draw_mode already false and returns immediately instead of recursing.
    draw_mode = false;
    draw_target = nullptr;
    draw_canvas = nullptr;
    draw_stroking = false;
    draw_adjusting = ADJUST_NONE;
    draw_magnet_source = QImage();
    draw_tone_source = QImage();
    draw_tone_mask = QImage();
    draw_sponge_source = QImage();
    draw_sponge_keep = QImage();
    draw_undo.clear();
    draw_undo_idx = -1;
    draw_layer_canvas = QImage(); // the active layer holds the pixels now (SyncDrawCanvas() above)
    emit DrawModeChanged(false); // keeps the panel's toggle button in sync on every exit path
    emit FreehandLayersChanged();

    if(!stick || !canvas || stick->freehand_layers.isEmpty())
        return;

    // The drawing is ALREADY sitting in the stick's own rotated frame (that's the whole point of
    // painting in a canvas pre-rotated by EnterDrawMode), so no re-rotation is needed here: the
    // skeleton and rotation stay the session's, and every layer is cut to its own painted pixels,
    // hidden ones included (hidden is not deleted), with the placement re-solved so nothing moves
    // (StickData::CroppedFreehand(), the one crop rule also used by the file writer and the
    // library). Nothing painted at all leaves an invisible 1x1 placeholder.
    stick->my_line = draw_orig_line;   // normal skeleton/origin/rotation
    stick->img_angle = draw_theta;     // follows the line, like an IMAGE
    stick->img_angle_offset = 0;
    stick->CropFreehandLayers();

    if(stick->view){
        stick->view->SyncHandleVisibility(); // back on, unless the stick is frozen
        stick->view->Refresh(0);
        stick->view->update();
    }
    my_animation->current_frame->UpdateIcon();
    my_animation->UpdateSelection(stick);
}

// ===== Pixel selection & free-transform (draw mode) ==================================
// Draw mode's selection sub-tools — rectangle (DT_SEL_RECT), lasso (DT_SEL_LASSO), polygon
// (DT_SEL_POLY) and magic wand (DT_WAND, MagicWandSelect()), chosen with SetDrawTool() — select
// a set of canvas pixels into draw_selection; the transform sub-tool (DT_TRANSFORM) wraps them
// in a move/scale/rotate gizmo that LOOKS identical to the stickfigure transformation box but is
// fully separate: it transforms PIXELS (not figures), exists only while draw_mode is active, and
// is discarded on draw-mode exit, on a switch to brush/eraser, or on Ctrl+D (all routed through
// DiscardPixelSelection()). Shift adds to / Alt subtracts from the set.
//
// Coordinates: SceneToCanvas()/CanvasToScene() convert between the canvas pixels (the canvas
//              is rotated with the stick, draw_theta) and the scene (draw_disp/draw_disp_inv,
//              the same transform the paint path uses), so selection math lines up with what
//              the brush painted.
// Selection:   DrawSelPress()/DrawSelMove()/DrawSelRelease() build a QRegion and hand it to
//              SetPixelSelection() (replace/add/subtract). PixelGizmo() is the transform about
//              the box centre; GizmoHandles()/HitPixelHandle() give the handle geometry/hit-test.
// Float:       a transform-tool press on a handle or inside the box lifts the pixels into
//              draw_float (LiftPixelFloat(), punching a transparent hole); CommitPixelFloat() bakes them back and records one
//              draw-local undo step (see the Freehand section's undo chain).
// Rendering:   drawForeground() paints the floating pixels, the marching-ants marquee, and the
//              gizmo — the gizmo via the SHARED DrawTransformHandles() with draw_outline=true.
// Beneficiaries: the draw-mode panel's Select/Lasso/Transform buttons (widget.cpp advanced_draw_tab tool
//              row). This subsystem is the pixel-space twin of the stickfigure transformation
//              box below; the only shared code is DrawTransformHandles() (the renderer).

/// @details Scene coord -> canvas pixel (measured from the canvas top-left): the inverse of
/// draw_disp used by the selection/hit-test path, paired with CanvasToScene() below. draw_disp
/// maps a canvas pixel measured from the canvas centre into the scene, so this un-maps and
/// re-centres. Identity fallback when there is no canvas (outside draw mode).
QPointF MyView::SceneToCanvas(const QPointF &scene) const
{
    if(!draw_canvas) return scene;
    QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    return draw_disp_inv.map(scene) + half;
}
/// @details Canvas pixel -> scene coord: the exact inverse of SceneToCanvas(), placing a
/// canvas pixel back where paint() draws it. Used to position handles/marquee in the scene.
QPointF MyView::CanvasToScene(const QPointF &canvas) const
{
    if(!draw_canvas) return canvas;
    QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    return draw_disp.map(canvas - half);
}

/// @details The canvas is painted rotated with the stick (draw_disp), but the selection box must
/// stay upright on screen. This rotation undoes the canvas's on-screen angle (draw_disp's x axis),
/// so the gizmo box, its handles and the rectangle tool work in this frame. draw_disp only changes
/// in EnterDrawMode(), so the frame is fixed for a whole session.
/// ponytail: rotation only; a flipped or non-uniformly scaled global transform (draw_branch) still
/// shears the box on screen. Upgrade: build the frame from draw_disp's full linear part.
QTransform MyView::SelFrame() const
{
    QTransform f;
    f.rotate(-atan2(draw_disp.m12(), draw_disp.m11()) * 180.0 / M_PI);
    return f;
}

/// @details The gizmo: translate+rotate+scale about the selection-box centre, built in the upright
/// frame (SelFrame()) and returned conjugated into canvas pixels, so the handles and the lifted
/// pixels share one transform. Identity when t/r=0 and s=1.
QTransform MyView::PixelGizmo() const
{
    QPointF c = draw_sel_box.center();
    QTransform g;
    g.translate(c.x() + draw_sel_t.x(), c.y() + draw_sel_t.y());
    g.rotate(draw_sel_r);
    g.scale(draw_sel_sx, draw_sel_sy);
    g.translate(-c.x(), -c.y());
    QTransform f = SelFrame();
    return f.inverted() * g * f; // canvas -> upright frame -> gizmo -> canvas
}

/// @details Handle positions (canvas px, gizmo applied): 0..3 corners TL,TR,BR,BL;
/// 4..7 edge mids top,right,bottom,left; 8 = rotation knob above the top edge. The box is
/// draw_sel_box in the upright frame, so it shows upright whatever the stick's rotation.
void MyView::GizmoHandles(QPointF out[9]) const
{
    QRectF r = draw_sel_box;
    QPointF base[9] = {
        r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(),
        (r.topLeft()+r.topRight())/2.0, (r.topRight()+r.bottomRight())/2.0,
        (r.bottomRight()+r.bottomLeft())/2.0, (r.bottomLeft()+r.topLeft())/2.0,
        QPointF(r.center().x(), r.top() - 24.0) // 24 px above top-mid (scales with gizmo)
    };
    QTransform g = SelFrame() * PixelGizmo(); // upright frame -> canvas, then the gizmo
    for(int i = 0; i < 9; i++)
        out[i] = g.map(base[i]);
}

/// @details Which pixel-gizmo handle a scene click grabs: 0-7 a scale handle, 8 the rotation
/// knob, -1 none. Handles are mapped to the scene (CanvasToScene) and matched within a screen-
/// constant radius (PolyPickRadius), so the pick feels the same at any zoom. Used by DrawSelPress.
int MyView::HitPixelHandle(const QPointF &scene) const
{
    if(draw_selection.isEmpty())
        return -1;
    QPointF handles[9];
    GizmoHandles(handles);
    float radius = const_cast<MyView*>(this)->PolyPickRadius(); // screen-constant, like the other handles
    for(int i = 0; i < 9; i++){
        if(QLineF(scene, CanvasToScene(handles[i])).length() <= radius)
            return i;
    }
    return -1;
}

/// @details Cut the selected pixels out of the canvas into draw_float (origin =
/// bounds.topLeft()), leaving a transparent hole — the standard "float on first transform"
/// so a move/scale/rotate drags real pixels and reveals what was underneath.
void MyView::LiftPixelFloat()
{
    if(!draw_canvas || draw_selection.isEmpty() || draw_float_active)
        return;
    QRect b = draw_sel_bounds;
    QRegion local = draw_selection.translated(-b.topLeft());
    QImage mask(b.size(), QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    // Build a stencil the size of the selection bounds: opaque black inside the selected
    // region, transparent everywhere else. QPainter::setClipRegion() (Qt) restricts the
    // subsequent fillRect() to that region, so painting black over the whole mask rect
    // only actually paints inside the selection shape (which may be a lasso, not a rect).
    { QPainter mp(&mask); mp.setClipRegion(local); mp.fillRect(mask.rect(), Qt::black); }

    draw_float = draw_canvas->copy(b);
    // CompositionMode_DestinationIn (Qt) keeps only the destination pixels where the drawn
    // image (mask) is opaque, using the mask's alpha as a keep/discard test — this erases
    // everything in draw_float outside the (possibly non-rectangular) selection shape.
    { QPainter fp(&draw_float);
      fp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
      fp.drawImage(0, 0, mask); }

    // CompositionMode_DestinationOut (Qt) is the inverse: it erases destination pixels where
    // the drawn image (mask) is opaque, punching the same selection shape as a transparent
    // hole in the live canvas — the pixels now live only in draw_float, ready to be dragged.
    { QPainter cp(draw_canvas);
      cp.setCompositionMode(QPainter::CompositionMode_DestinationOut);
      cp.drawImage(b.topLeft(), mask); }
    draw_float_active = true;
}

/// @details Bake the transformed float back into the canvas and record one draw-undo step.
/// No-op (and no undo push) when nothing is floating.
void MyView::CommitPixelFloat()
{
    if(!draw_canvas || !draw_float_active)
        return;
    // draw_float's pixel (0,0) is draw_sel_bounds.topLeft() in canvas space (that's where
    // LiftPixelFloat() copied it from), so fromTranslate() re-places it there first. For
    // `A * B`, QTransform::operator* transforms a point by A, then by B — the opposite order
    // from chained .translate()/.rotate()/.scale() calls, which apply last-called-first — so
    // PixelGizmo()'s live rotate/scale/move (centred on that same box) is applied afterwards.
    QTransform m = QTransform::fromTranslate(draw_sel_bounds.left(), draw_sel_bounds.top())
                 * PixelGizmo();
    QPainter cp(draw_canvas);
    cp.setRenderHint(QPainter::SmoothPixmapTransform);
    cp.setTransform(m);
    cp.drawImage(0, 0, draw_float);
    cp.end();
    draw_float_active = false;
    draw_float = QImage();
    PushDrawUndo();                                      // the transformation is a local undo step
}

/// @details Commit any float, then forget the selection and reset the gizmo. Reached from a
/// tool switch to brush/eraser, Ctrl+D and draw-mode exit.
void MyView::DiscardPixelSelection()
{
    CommitPixelFloat();
    draw_selection = QRegion();
    draw_sel_bounds = QRect();
    draw_sel_t = QPointF(); draw_sel_r = 0; draw_sel_sx = draw_sel_sy = 1;
    draw_sel_gesture = 0;
    draw_lasso.clear();
    if(draw_target && draw_target->view){
        draw_target->view->update();
        if(viewport()) viewport()->update();
    }
}

/// @details Apply a freshly-drawn region with the current op (replace/add/subtract), then
/// recompute the gizmo box and reset the transform. Committing any prior float first keeps
/// the invariant "at most one of {plain mask, floating transform}".
void MyView::SetPixelSelection(const QRegion &r, int op)
{
    CommitPixelFloat();
    if(op == 1)      draw_selection = draw_selection.united(r);
    else if(op == 2) draw_selection = draw_selection.subtracted(r);
    else             draw_selection = r;
    // clamp to the canvas: nothing is selected outside the existing pixels
    if(draw_canvas)
        draw_selection = draw_selection.intersected(draw_canvas->rect());
    draw_sel_bounds = draw_selection.boundingRect();
    QPainterPath outline; outline.addRegion(draw_selection);
    draw_sel_box = SelFrame().inverted().map(outline).boundingRect(); // the upright box around it
    draw_sel_t = QPointF(); draw_sel_r = 0; draw_sel_sx = draw_sel_sy = 1;
}

/// @details Leaving the transform tool with lifted pixels: they are stamped where the gizmo put
/// them, and the selection moves there too, so the selection tools go on from what is shown.
/// The selection outline is mapped through the gizmo and filled back into a region (XOR of the
/// outline's polygons, so a hole cut with Alt stays a hole). No-op when nothing is floating.
void MyView::BakePixelTransform()
{
    if(!draw_float_active)
        return;
    QPainterPath outline; outline.addRegion(draw_selection);
    QRegion moved;
    for(const QPolygonF &poly : PixelGizmo().map(outline.simplified()).toFillPolygons())
        moved = moved.xored(QRegion(poly.toPolygon(), Qt::OddEvenFill));
    SetPixelSelection(moved, 0); // commits the float with the live gizmo first, then resets it
}

/// @details Selection menu "Select inverse pixels": the canvas minus the current selection
/// (all of it when nothing is selected). A transformed float is baked first, so the inverse is
/// taken of what is shown.
void MyView::InvertPixelSelection()
{
    if(!draw_mode || !draw_canvas)
        return;
    BakePixelTransform();
    SetPixelSelection(QRegion(draw_canvas->rect()).subtracted(draw_selection), 0);
    if(draw_target && draw_target->view)
        draw_target->view->update();
    viewport()->update();
}

/// @details Photoshop's "Smooth": the coverage is blurred and cut back at 50%, which rounds
/// corners and removes whatever is narrower than about the width, and keeps the region
/// hard-edged (a QRegion has no partial pixels, so a feather is not possible). Two box passes of
/// half the width approximate a gaussian reaching about @p width pixels. Shared by Selection >
/// Smooth selection and the magic wand's smoothness.
static QRegion SmoothRegion(const QRegion &region, int width)
{
    const int r = (width + 1) / 2;
    const QRect area = region.boundingRect().adjusted(-2*r, -2*r, 2*r, 2*r);
    const int w = area.width(), h = area.height();
    QVector<int> grid(w * h, 0);
    for(const QRect &rc : region.translated(-area.topLeft()))
        for(int y = rc.top(); y <= rc.bottom(); y++)
            for(int x = rc.left(); x <= rc.right(); x++)
                grid[y*w + x] = 255;
    BoxBlur(grid, w, h, r);
    BoxBlur(grid, w, h, r);
    // back to a region the native way: opaque pixels -> 1-bit mask -> QRegion(QBitmap)
    QImage cut(w, h, QImage::Format_ARGB32);
    for(int y = 0; y < h; y++){
        QRgb *row = reinterpret_cast<QRgb*>(cut.scanLine(y));
        for(int x = 0; x < w; x++)
            row[x] = grid[y*w + x] >= 128 ? qRgba(0, 0, 0, 255) : qRgba(0, 0, 0, 0);
    }
    return QRegion(QBitmap::fromImage(cut.createAlphaMask())).translated(area.topLeft());
}

/// @details Smooths the whole selection through SmoothRegion(). A floating transform is baked
/// first, as Select inverse does.
void MyView::SmoothPixelSelection(int width)
{
    if(!draw_mode || !draw_canvas || width < 1)
        return;
    BakePixelTransform();
    if(draw_selection.isEmpty())
        return;
    SetPixelSelection(SmoothRegion(draw_selection, width), 0);
    if(draw_target && draw_target->view)
        draw_target->view->update();
    viewport()->update();
}

/// @details Photoshop's "Expand"/"Contract" with a round reach: growing selects every pixel
/// within @p amount pixels (euclidean) of the selection, shrinking keeps only the pixels at least
/// that far inside it (the inverse grown, inverted back; outside the bounding box counts as
/// unselected). Per row the horizontal distance to the nearest seed pixel is computed first, then
/// a pixel is hit when some row within the disc has a seed inside the disc's half-width there.
/// ponytail: O(area * amount); an exact distance transform if large reaches on big canvases lag.
/// A floating transform is baked first, as Select inverse does.
void MyView::GrowPixelSelection(int amount)
{
    if(!draw_mode || !draw_canvas || amount == 0)
        return;
    BakePixelTransform();
    if(draw_selection.isEmpty())
        return;
    const bool shrink = amount < 0;
    const int r = qAbs(amount);
    // growing needs room for the new pixels; shrinking one ring of outside pixels to erode from
    const int margin = shrink ? 1 : r;
    const QRect area = draw_selection.boundingRect().adjusted(-margin, -margin, margin, margin);
    const int w = area.width(), h = area.height();
    // the seeds: the selection to grow, or what lies outside it to shrink
    QVector<char> seed(w * h, shrink ? 1 : 0);
    for(const QRect &rc : draw_selection.translated(-area.topLeft()))
        for(int y = rc.top(); y <= rc.bottom(); y++)
            for(int x = rc.left(); x <= rc.right(); x++)
                seed[y*w + x] = shrink ? 0 : 1;
    // horizontal distance to the nearest seed in the same row, capped past the reach
    const int none = r + 1;
    QVector<int> dist(w * h);
    for(int y = 0; y < h; y++){
        int d = none;
        for(int x = 0; x < w; x++){
            d = seed[y*w + x] ? 0 : qMin(d + 1, none);
            dist[y*w + x] = d;
        }
        d = none;
        for(int x = w - 1; x >= 0; x--){
            d = seed[y*w + x] ? 0 : qMin(d + 1, none);
            dist[y*w + x] = qMin(dist[y*w + x], d);
        }
    }
    QVector<int> half(r + 1); // the disc's half-width at each row offset
    for(int dy = 0; dy <= r; dy++)
        half[dy] = int(std::sqrt(double(r*r - dy*dy)));
    QImage cut(w, h, QImage::Format_ARGB32);
    for(int y = 0; y < h; y++){
        QRgb *row = reinterpret_cast<QRgb*>(cut.scanLine(y));
        for(int x = 0; x < w; x++){
            bool hit = false;
            for(int dy = qMax(-r, -y); dy <= qMin(r, h - 1 - y) && !hit; dy++)
                hit = dist[(y + dy)*w + x] <= half[qAbs(dy)];
            row[x] = hit != shrink ? qRgba(0, 0, 0, 255) : qRgba(0, 0, 0, 0);
        }
    }
    SetPixelSelection(QRegion(QBitmap::fromImage(cut.createAlphaMask())).translated(area.topLeft()), 0);
    if(draw_target && draw_target->view)
        draw_target->view->update();
    viewport()->update();
}

/// @details A gradient tints with its first stop and a texture with its colour (which holds its
/// opacity): the raster tools paint one colour.
QColor MyView::FillColor() const
{
    if(const QGradient *g = my_brush.gradient())
        return g->stops().isEmpty() ? QColor(Qt::black) : g->stops().first().second;
    return my_brush.color();
}

/// @details Pattern mode of the brush and bucket: a texture sits in the scene exactly as a stick
/// fill that does not follow the stick does (its brush transform maps the tile to scene units), so
/// dabs, strokes, sessions and neighbouring sticks all line up on one pattern. Mapped here into
/// canvas pixels through draw_disp_inv, the inverse of the transform the canvas is painted with.
QBrush MyView::CanvasPaint(const QPointF &origin) const
{
    if(my_brush.style() != Qt::TexturePattern || !draw_canvas)
        return QBrush(FillColor());
    QBrush paint = my_brush;
    // tile -> scene (the brush's own transform) -> centred canvas pixel -> raw canvas pixel -> image pixel
    const QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
    paint.setTransform(my_brush.transform() * draw_disp_inv
                       * QTransform::fromTranslate(half.x() - origin.x(), half.y() - origin.y()));
    return paint;
}

/// @details With a selection the bucket fills it, and a click outside it does nothing (the
/// selection is what the user marked to paint). Without one it flood-fills the 4-connected area
/// whose colour is within a tolerance of the clicked pixel, the usual "closed area": strokes
/// bound it, an open area runs to the canvas edge. The fill colour keeps its alpha, i.e. the
/// Style column's fill opacity. "No fill" paints nothing.
/// ponytail: fixed tolerance and no grow, so a soft-edged stroke keeps a thin unfilled halo
/// against the fill; a tolerance control / a 1 px grow if that shows.
void MyView::BucketFill(const QPointF &scene)
{
    if(!draw_canvas || my_brush.style() == Qt::NoBrush)
        return;
    const QPoint seed = SceneToCanvas(scene).toPoint();
    if(!draw_canvas->rect().contains(seed))
        return;
    QVector<QRect> runs; // the pixels to fill, as non-overlapping rects
    if(!draw_selection.isEmpty()){
        if(!draw_selection.contains(seed))
            return;
        for(const QRect &rc : draw_selection)
            runs.append(rc);
    } else {
        runs = FloodRuns(seed, 32);
    }
    QPainter p(draw_canvas);
    const QBrush paint = CanvasPaint();
    if(paint.style() == Qt::TexturePattern)
        p.setOpacity(ReadPaintOpacity(my_brush)); // a texture keeps its opacity in its colour, which Qt does not paint
    for(const QRect &rc : runs)
        p.fillRect(rc, paint);
    p.end();
    PushDrawUndo();
    if(draw_target && draw_target->view){
        draw_target->view->Refresh(0);
        draw_target->view->update();
    }
}

/// @details Scanline flood fill on the raw premultiplied pixels (a transparent pixel is 0 whatever
/// its colour was); each horizontal run is one rect, and every span of reachable pixels in the
/// rows above and below pushes one seed. The bucket fills these runs, the magic wand selects them.
QVector<QRect> MyView::FloodRuns(const QPoint &seed, int tolerance) const
{
    QVector<QRect> runs;
    const int w = draw_canvas->width(), h = draw_canvas->height();
    auto raw = [this](int x, int y){ return reinterpret_cast<const QRgb*>(draw_canvas->constScanLine(y))[x]; };
    const QRgb target = raw(seed.x(), seed.y());
    QVector<uchar> done(w * h, 0);
    auto fillable = [&](int x, int y){
        if(done[y*w + x])
            return false;
        const QRgb c = raw(x, y);
        return qAbs(qRed(c) - qRed(target)) <= tolerance && qAbs(qGreen(c) - qGreen(target)) <= tolerance
            && qAbs(qBlue(c) - qBlue(target)) <= tolerance && qAbs(qAlpha(c) - qAlpha(target)) <= tolerance;
    };
    QVector<QPoint> todo { seed };
    while(!todo.isEmpty()){
        const QPoint p = todo.takeLast();
        const int y = p.y();
        if(!fillable(p.x(), y))
            continue;
        int left = p.x(), right = p.x();
        while(left > 0 && fillable(left - 1, y))
            left--;
        while(right < w - 1 && fillable(right + 1, y))
            right++;
        for(int x = left; x <= right; x++)
            done[y*w + x] = 1;
        runs.append(QRect(left, y, right - left + 1, 1));
        for(int ny : { y - 1, y + 1 }){
            if(ny < 0 || ny >= h)
                continue;
            bool in_span = false;
            for(int x = left; x <= right; x++){
                const bool f = fillable(x, ny);
                if(f && !in_span)
                    todo.append(QPoint(x, ny));
                in_span = f;
            }
        }
    }
    return runs;
}

/// @details The flood's runs are painted into a canvas-sized mask and read back as one QRegion
/// (uniting thousands of one-row rects one by one is quadratic). The smoothing applies to the
/// picked area only, so a Shift-add does not erode what was selected before. No undo step:
/// selections are not undoable anywhere. No float can exist here: leaving the transform tool
/// bakes it (SetDrawTool()).
void MyView::MagicWandSelect(const QPointF &scene, Qt::KeyboardModifiers mods)
{
    if(!draw_canvas)
        return;
    const QPoint seed = SceneToCanvas(scene).toPoint();
    if(!draw_canvas->rect().contains(seed))
        return;
    QImage mask(draw_canvas->size(), QImage::Format_ARGB32);
    mask.fill(Qt::transparent);
    QPainter p(&mask);
    for(const QRect &rc : FloodRuns(seed, draw_wand_tolerance))
        p.fillRect(rc, Qt::black);
    p.end();
    QRegion picked(QBitmap::fromImage(mask.createAlphaMask()));
    if(draw_wand_smooth > 0){
        // ponytail: an area narrower than the width smooths away entirely; keep it raw rather
        // than have the click silently clear the selection
        const QRegion smoothed = SmoothRegion(picked, draw_wand_smooth);
        if(!smoothed.isEmpty())
            picked = smoothed;
    }
    const int op = IsHeld(HK_ADD, mods) ? 1 : IsHeld(HK_REMOVE, mods) ? 2 : 0;
    SetPixelSelection(picked, op);
    if(draw_target && draw_target->view)
        draw_target->view->update();
    if(viewport())
        viewport()->update();
}

/// @details Switch draw sub-tool. Choosing a stroke tool (brush, eraser, smudge, blur, burn, dodge,
/// sponge, magnet) discards the pixel selection (spec); switching between the selection tools and the transform
/// tool keeps it, so add/subtract can continue, and leaving the transform tool bakes its transform
/// (BakePixelTransform()). The bucket keeps the selection too: it is what it fills.
/// draw_eraser stays in sync for the paint path.
void MyView::SetDrawTool(int t)
{
    if(draw_sel_gesture == 6)
        FinishPolySelection(false);
    const bool stroke_tool = t == DT_BRUSH || t == DT_ERASER || t == DT_SMUDGE || t == DT_BLUR || t == DT_BURN
                          || t == DT_DODGE || t == DT_SPONGE || t == DT_MAGNET;
    if(stroke_tool && draw_tool != t)
        DiscardPixelSelection();
    else if(draw_tool == DT_TRANSFORM && t != DT_TRANSFORM)
        BakePixelTransform();
    draw_tool = t;
    if(t != DT_SPONGE){ // two canvas-sized images only the sponge reads
        draw_sponge_source = QImage();
        draw_sponge_keep = QImage();
    }
    draw_eraser = (t == DT_ERASER);
    if(viewport()){
        viewport()->setCursor((t == DT_SEL_RECT || t == DT_SEL_LASSO || t == DT_SEL_POLY || t == DT_FILL
                               || t == DT_RECT || t == DT_ELLIPSE || t == DT_WAND) ? Qt::CrossCursor
                              : t == DT_TRANSFORM ? Qt::SizeAllCursor : Qt::ArrowCursor);
        viewport()->update(); // the gizmo shows only with the transform tool
    }
    if(draw_target && draw_target->view)
        draw_target->view->update(); // a baked transform changed the canvas
}

/// @details Pixel-tool mouse press. The selection tools only select: a press starts a new
/// region gesture (rect rubber-band, lasso, or a polygon built one click per vertex), replacing
/// the selection, or adding to it with Shift / subtracting with Alt. The transform tool only
/// transforms the existing selection: a click on a handle starts scale/rotate and a click inside
/// the box starts a move (both lift the pixels right here, at the press); a click outside the
/// box does nothing. With nothing selected, a
/// click anywhere selects the whole layer (its painted pixels' bounds) and starts a move.
void MyView::DrawSelPress(const QPointF &scene, Qt::KeyboardModifiers mods)
{
    if(draw_tool == DT_TRANSFORM){
        if(draw_selection.isEmpty()){
            const QRect painted = draw_canvas ? OpaqueBounds(*draw_canvas) : QRect();
            if(painted.isEmpty())
                return;                                 // an empty layer has nothing to move
            SetPixelSelection(QRegion(painted), 0);
            LiftPixelFloat();
            draw_sel_gesture = 3;
            draw_sel_t0 = draw_sel_t;
            draw_sel_p0 = SceneToCanvas(scene);
            if(viewport()) viewport()->update();        // the gizmo appears at once
            return;
        }
        int h = HitPixelHandle(scene);
        if(h == 8){                                     // rotation knob
            LiftPixelFloat();
            draw_sel_gesture = 5;
            draw_sel_r0 = draw_sel_r;
            // QRectF::center() gives the box's centre in canvas pixels (untransformed); mapping
            // it through PixelGizmo() (Qt QTransform::map()) applies the *current* live rotate/
            // scale/move so the pivot tracks the box as the user has already dragged it, not its
            // original position; CanvasToScene() then converts that canvas-pixel point into scene
            // coordinates, since `scene` (the mouse position) and QLineF::angle() below both work
            // in scene space.
            QPointF c = CanvasToScene((SelFrame() * PixelGizmo()).map(draw_sel_box.center()));
            draw_sel_ang0 = QLineF(c, scene).angle();     // pointer-to-pivot angle at gesture start
            return;
        }
        if(h >= 0){                                     // scale handle
            LiftPixelFloat();
            draw_sel_gesture = 4;
            draw_sel_handle = h;
            draw_sel_sx0 = draw_sel_sx; draw_sel_sy0 = draw_sel_sy;
            return;
        }
        // inside the box (post-gizmo) = move
        QPointF cp = SceneToCanvas(scene);
        if((SelFrame() * PixelGizmo()).map(draw_sel_box).containsPoint(cp, Qt::OddEvenFill)){
            LiftPixelFloat();
            draw_sel_gesture = 3;
            draw_sel_t0 = draw_sel_t;
            draw_sel_p0 = cp;                           // anchor in canvas px
        }
        return;
    }

    QPointF cp = SceneToCanvas(scene);
    if(draw_sel_gesture == 6){                          // polygon in progress: add a vertex
        // a click within 6 screen px of the first vertex closes it
        QPoint first = mapFromScene(CanvasToScene(draw_lasso.first()));
        if(draw_lasso.size() >= 3 && (mapFromScene(scene) - first).manhattanLength() <= 6)
            FinishPolySelection(true);
        else
            draw_lasso << cp;
        if(viewport()) viewport()->update();
        return;
    }

    // new selection (replace, or add/subtract with Shift/Alt)
    draw_sel_op = IsHeld(HK_ADD, mods) ? 1 : IsHeld(HK_REMOVE, mods) ? 2 : 0;
    if(draw_tool == DT_SEL_POLY){
        draw_sel_gesture = 6;
        draw_lasso.clear();
        draw_lasso << cp;
    } else if(draw_tool == DT_SEL_LASSO){
        draw_sel_gesture = 2;
        draw_lasso.clear();
        draw_lasso << cp;
    } else {
        draw_sel_gesture = 1;
        draw_sel_p0 = cp;
        draw_lasso.clear();
        draw_lasso << cp << cp;                         // p0 and p1 live for the rectangle preview
    }
}

/// @details Per-gesture drag update (mouseMoveEvent, left button held). Dispatches on
/// draw_sel_gesture: 1/2 grow the rubber-band rectangle / lasso polyline; 3 translates the
/// gizmo; 4 scales it about the box centre (corners = both axes, edge mids = one, recovered in
/// the rotated-but-unscaled frame so the axes stay meaningful); 5 rotates about the box centre.
/// Repaints so drawForeground shows the live selection/float.
void MyView::DrawSelMove(const QPointF &scene)
{
    QPointF cp = SceneToCanvas(scene);
    switch(draw_sel_gesture){
    case 1: draw_lasso.clear(); draw_lasso << draw_sel_p0 << cp; break; // rectangle: 2 live vertices
    case 2: draw_lasso << cp; break;                                    // lasso: accumulates the points
    case 3: // move (draw_sel_t is in the upright frame; SelFrame() is a pure rotation, so the
            // canvas-pixel drag vector maps straight into it)
        draw_sel_t = draw_sel_t0 + SelFrame().inverted().map(cp - draw_sel_p0);
        break;
    case 4: { // scale about box centre (corners scale both axes; edge mids scale only one)
        QPointF c = draw_sel_box.center();
        // Build the box's rotation+move (no scale) as its own QTransform, then invert it: mapping
        // the live cursor position (cp, still in canvas pixels) through that inverse undoes the
        // gizmo's current rotation/translation, landing the cursor back in the box's own rigid
        // (unscaled, unrotated) frame. That keeps the two scale axes meaningful (aligned to the
        // box's own top/side edges) no matter how far the box has already been rotated.
        QTransform rigid; rigid.translate(c.x()+draw_sel_t.x(), c.y()+draw_sel_t.y());
        rigid.rotate(draw_sel_r); rigid.translate(-c.x(), -c.y());
        QPointF u = rigid.inverted().map(SelFrame().inverted().map(cp)); // u - c = scale * (base - c)
        QRectF r = draw_sel_box;
        QPointF base[8] = { r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(),
            (r.topLeft()+r.topRight())/2.0, (r.topRight()+r.bottomRight())/2.0,
            (r.bottomRight()+r.bottomLeft())/2.0, (r.bottomLeft()+r.topLeft())/2.0 };
        QPointF h = base[draw_sel_handle];
        bool horiz = (draw_sel_handle != 4 && draw_sel_handle != 6); // top/bottom mid = Y only
        bool vert  = (draw_sel_handle != 5 && draw_sel_handle != 7); // left/right mid = X only
        if(horiz && qAbs(h.x() - c.x()) > 1e-3) draw_sel_sx = (u.x() - c.x()) / (h.x() - c.x());
        if(vert  && qAbs(h.y() - c.y()) > 1e-3) draw_sel_sy = (u.y() - c.y()) / (h.y() - c.y());
        break;
    }
    case 5: { // rotate about box centre
        // Same pivot as DrawSelPress: the box centre, mapped through the live PixelGizmo()
        // transform and converted from canvas pixels to scene coordinates, so it matches the
        // frame of `scene` (the current mouse position) that QLineF() below measures against.
        QPointF c = CanvasToScene((SelFrame() * PixelGizmo()).map(draw_sel_box.center()));
        double a = QLineF(c, scene).angle();
        draw_sel_r = draw_sel_r0 - (a - draw_sel_ang0); // QLineF::angle() increases counter-clockwise
        break;
    }
    default: return;
    }
    if(draw_target && draw_target->view){
        draw_target->view->update();
        if(viewport()) viewport()->update();
    }
}

/// @details Closes (or drops) the polygonal selection built by DT_SEL_POLY clicks. Reached from a
/// click on the first vertex, a double click, Enter (commit) and Esc or a tool switch (drop).
void MyView::FinishPolySelection(bool commit)
{
    if(commit && draw_lasso.size() >= 3)
        SetPixelSelection(QRegion(draw_lasso.toPolygon()), draw_sel_op);
    draw_lasso.clear();
    draw_sel_gesture = 0;
    if(draw_target && draw_target->view){
        draw_target->view->update();
        if(viewport()) viewport()->update();
    }
}

/// @details Ends a gesture (mouseReleaseEvent). A rectangle (1) or lasso (2) is finalized into
/// the selection via SetPixelSelection() with the pending op; the lasso needs >=3 points. A
/// move/scale/rotate (3/4/5) needs nothing here — its gizmo state is already live and the
/// lifted float stays active until it is committed (DiscardPixelSelection/CommitPixelFloat).
void MyView::DrawSelRelease(const QPointF &scene)
{
    if(draw_sel_gesture == 6)                           // polygon: stays open across clicks
        return;
    QPointF cp = SceneToCanvas(scene);
    if(draw_sel_gesture == 1){                          // rectangle
        // draw_sel_p0 is the first corner clicked, cp the corner under the cursor now. The
        // rectangle is upright on screen (as its rubber-band preview), so it is built in the
        // upright frame (SelFrame()) and mapped back into canvas pixels, where it is a rotated
        // polygon. .normalized() (Qt) orders the corners whatever the drag direction;
        // .intersected() clips the region so the selection never reaches outside the image.
        QTransform f = SelFrame();
        QRectF box = QRectF(f.inverted().map(draw_sel_p0), f.inverted().map(cp)).normalized();
        QRegion rc = QRegion(f.map(box).toPolygon()).intersected(draw_canvas->rect());
        if(!rc.isEmpty())
            SetPixelSelection(rc, draw_sel_op);
    } else if(draw_sel_gesture == 2){                   // lasso
        draw_lasso << cp;
        if(draw_lasso.size() >= 3)
            SetPixelSelection(QRegion(draw_lasso.toPolygon()), draw_sel_op);
        draw_lasso.clear();
    }
    // gesture 3/4/5 (move/scale/rotate): the gizmo state is already updated; the float stays
    // active until it is merged (Ctrl+D, tool change, exit)
    draw_sel_gesture = 0;
    if(draw_target && draw_target->view){
        draw_target->view->update();
        if(viewport()) viewport()->update();
    }
}

/// @details Shared predicate: the two stick types whose vertices the polygon/multiline
/// tools and the Ctrl selection of NOTOOL can edit.
static bool IsVertexStick(const StickData *s)
{
    return s->stick_type == StickData::POLYGON || s->stick_type == StickData::MULTILINE;
}

/**
 * @details The DRAWPOLY/DRAWMULTI session target is deliberately never stored as a
 * pointer: an undo, frame switch or delete mid-session would leave it dangling.
 * CurrentStick() is already kept valid by those paths, so re-deriving it (with a
 * type/view check) each time is both simpler and safe.
 */
StickData *MyView::PolySessionStick(qint32 wanted_type)
{
    if(my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    StickData *cs = my_animation->CurrentFrame()->CurrentStick();
    if(cs != nullptr && cs->stick_type == wanted_type && cs->view)
        return cs;
    return nullptr;
}

/// @details The figure being edited is made the snapshot's current figure, so the restore leaves
/// it current: its rows are the ones the Variations tab shows.
bool MyView::EditVariations(StickFigure *figure, const std::function<void(StickFigureData &)> &edit)
{
    Frame *frame = my_animation->current_frame;
    const int figure_index = frame ? frame->stick_figures.indexOf(figure) : -1;
    if(figure_index < 0)
        return false;
    if(draw_mode)
        ExitDrawMode(); // finalize the canvas before the snapshot (as ConvertStick())
    ExitVectorMode();
    StoreUndo();
    FrameData *snapshot = ExtractFrameData(*frame);
    snapshot->current_stick_figure = snapshot->stick_figures[figure_index];
    EditFigureInFrame(*snapshot, figure_index, edit);
    RestoreFrameSnapshot(CMD_SIMPLE, MODE_REDO, snapshot); // the plain branch: rebuild the current frame
    delete snapshot;
    return true;
}

bool MyView::EditStickVariations(const std::function<void(StickData &)> &edit)
{
    StickData *stick = SingleSelectedStick();
    if(stick == nullptr)
        return false;
    StickFigure *figure = my_animation->CurrentFrame()->CurrentStickFigure();
    const int stick_index = figure->stick_list.indexOf(stick);
    return EditVariations(figure, [&](StickFigureData &data){
        StickData *copy = data.stick_list[stick_index];
        edit(*copy);
        data.current_stick = copy;
    });
}

/// @details Mirrors the Delete key for the last variation, snapshot included.
void MyView::DeleteStickVariation(int index)
{
    StickData *stick = SingleSelectedStick();
    if(stick == nullptr)
        return;
    if(stick->variations.Count() > 1){
        EditStickVariations([index](StickData &data){ RemoveVariation(data, index); });
        return;
    }
    StickFigure *figure = my_animation->CurrentFrame()->CurrentStickFigure();
    if(draw_mode)
        ExitDrawMode();
    ExitVectorMode();
    StoreUndo();
    if(stick == figure->master_stick && my_animation->current_frame->stick_figures.count() > 1){
        // the master takes its layer along, as with the Delete key
        my_stick_figure_widget_list->clearSelection();
        if(figure->linked_item)
            figure->linked_item->setSelected(true);
        DeleteStickFigure();
        return;
    }
    DeleteWholeStick(stick);
}

void MyView::DeleteFigureVariation(int index)
{
    Frame *frame = my_animation->current_frame;
    StickFigure *figure = frame ? frame->CurrentStickFigure() : nullptr;
    if(figure == nullptr)
        return;
    if(figure->variations.Count() > 1){
        EditVariations(figure, [index](StickFigureData &data){ RemoveVariation(data, index); });
        return;
    }
    if(frame->stick_figures.count() < 2){ // checked here so a refusal leaves no undo step behind
        QMessageBox::about(this, "error", "There must be at least one stickfigure layer in the scene");
        return;
    }
    if(draw_mode)
        ExitDrawMode();
    ExitVectorMode();
    StoreUndo();
    my_stick_figure_widget_list->clearSelection();
    if(figure->linked_item)
        figure->linked_item->setSelected(true); // DeleteStickFigure() deletes the selected row
    DeleteStickFigure();
}

/**
 * @details Replicates the single-stick half of the Delete-key handler (keyPressEvent):
 * StickFigure::DeleteStick() plus pruning the removed sticks from total_sticks and
 * refreshing the icons. Used where a stick goes outside the Delete key: DRAWMULTI's
 * Esc-cancel, a cancelled or empty DRAWTEXT prompt (DrawCmd()), the "one vertex left" rule
 * (DeleteVertex()), and deleting a non-master stick's last variation (DeleteStickVariation()).
 * The caller has already taken the undo snapshot.
 */
void MyView::DeleteWholeStick(StickData *stick)
{
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig == nullptr)
        return;
    int idx = fig->stick_list.indexOf(stick);
    if(idx < 0)
        return;
    QList<StickData*> old_stick_list = fig->stick_list;
    fig->DeleteStick(idx);
    for(StickData *s : old_stick_list){
        if(!fig->stick_list.contains(s))
            my_animation->CurrentFrame()->total_sticks.removeAll(s);
    }
    my_animation->CurrentFrame()->num_of_items = my_animation->CurrentFrame()->total_sticks.length();
    my_animation->CurrentFrame()->CurrentStick() = fig->stick_list.isEmpty() ? nullptr
                                                                             : fig->master_stick;
    fig->UpdateIcon();
    if(fig->linked_item)
        fig->linked_item->setIcon(*fig->stick_figure_icon);
    my_animation->current_frame->UpdateIcon();
}

/**
 * @details The one vertex-deletion rule shared by Alt+click (in and out of a drawing
 * session) and the Delete key: StickGraphicsItem::DeletePolygonPoint() refuses to leave a
 * MULTILINE with a single vertex, and then the stick goes as a whole. The stick is made
 * current first because DeleteWholeStick() works on the current figure. The caller has
 * already taken the undo snapshot.
 */
bool MyView::DeleteVertex(StickData *stick, int vertex_idx)
{
    my_animation->UpdateSelection(stick);
    if(stick->view->DeletePolygonPoint(vertex_idx))
        return true;
    if(stick->stick_type == StickData::MULTILINE){
        DeleteWholeStick(stick);
        return false;
    }
    return true;
}

/**
 * @details Delete-key half of the Ctrl vertex selection (NOTOOL/CLAMP, mousePressEvent):
 * one undo step for every selected vertex of every stick in the frame. Each deletion
 * remaps the stick's own selection set (DeletePolygonPoint()), and a MULTILINE vertex takes
 * its branches along — selected vertices among them simply drop out of the set.
 */
bool MyView::DeleteSelectedVertices()
{
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return false;
    QList<StickData*> holders;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks)
        if(IsVertexStick(s) && s->view && !s->view->selected_vertices.isEmpty())
            holders << s;
    if(holders.isEmpty())
        return false;
    StoreUndo();
    for(StickData *s : holders){
        // a stick deleted as a whole takes its children with it, which may be in this list
        if(!my_animation->CurrentFrame()->total_sticks.contains(s))
            continue;
        while(!s->view->selected_vertices.isEmpty()){
            int idx = *s->view->selected_vertices.begin();
            int before = s->view->selected_vertices.size();
            if(!DeleteVertex(s, idx))
                break; // the whole stick is gone, with its selection
            // once deleted, the vertex leaves the (remapped) selection by itself; if it stayed
            // where it was the deletion was refused: remove it, or the loop never ends
            if(s->view->selected_vertices.size() >= before)
                s->view->selected_vertices.remove(idx);
        }
    }
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig != nullptr){
        fig->UpdateIcon();
        if(fig->linked_item)
            fig->linked_item->setIcon(*fig->stick_figure_icon);
    }
    my_animation->current_frame->UpdateIcon();
    return true;
}

/**
 * @details One control, two roles (spec): the next vertices drawn, and the vertices already
 * selected. Here rather than in the Widget lambda so the model half is reachable from the
 * test binary, which does not link widget.cpp.
 */
void MyView::SetVertexCap(qint32 cap)
{
    my_vertex_cap = cap;
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return;
    StickData *cs = my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr || cs->stick_type != StickData::MULTILINE || !cs->view
            || cs->view->selected_vertices.isEmpty())
        return;
    StoreUndo();
    QList<qint32> caps = cs->MultilineCaps();
    for(int idx : cs->view->selected_vertices)
        if(idx >= 0 && idx < caps.length())
            caps[idx] = cap;
    cs->vertex_caps = caps;
    cs->view->Refresh(0);
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig != nullptr){
        fig->UpdateIcon();
        if(fig->linked_item)
            fig->linked_item->setIcon(*fig->stick_figure_icon);
    }
    my_animation->current_frame->UpdateIcon();
}

/// @brief The anchors of a one-subpath @p path, as a shape's nodes in the path's own space: a line
///        is a straight segment, a cubic hands its control points to the two anchors' handles.
/// @param closed set true when the path ends where it starts (a closed CurvedPath()); that last,
///        duplicate anchor is dropped and its incoming handle moves to the first one.
/// @details QPainterPath stores quadTo() as a cubic, so CurvedPath()'s rounded corners come out exact.
static QList<VectorNode> PathNodes(const QPainterPath &path, bool *closed)
{
    QList<VectorNode> nodes;
    for(int i = 0; i < path.elementCount(); i++){
        VectorNode node;
        if(path.elementAt(i).isCurveTo()){ // Qt: always after a point, followed by its 2 data elements
            const QPointF c1 = path.elementAt(i), c2 = path.elementAt(i + 1);
            node.pos = path.elementAt(i + 2);
            nodes.last().out_handle = c1 - nodes.last().pos;
            node.in_handle = c2 - node.pos;
            i += 2;
        }
        else
            node.pos = path.elementAt(i);
        nodes << node;
    }
    *closed = nodes.size() > 2 && nodes.first().pos == nodes.last().pos;
    if(*closed)
        nodes.first().in_handle = nodes.takeLast().in_handle;
    return nodes;
}

/// @brief Splices the closed anchor loop @p loop into the closed loop @p into through a zero-width
///        cut between their two nearest anchors (both ends of the cut are doubled, the cut straight).
/// @details A VectorShape is ONE contour (a single node loop) and VectorPath() fills it with Qt's
/// default odd-even rule. To keep several closed loops in one shape (glyph counters, holes in a
/// traced drawing, separate pieces of one colour) each extra loop is joined to the accumulated one
/// through a "keyhole", a zero-width cut:
///  1. Find the pair of anchors (one in @p into, one in @p loop) with the smallest squared
///     distance. Brute force, O(n*m) over the two anchor counts.
///  2. Walk @p into up to its anchor A, step to the loop's anchor B, go all the way round the loop
///     back to B, step back to A and carry on along @p into.
///  3. A and B each appear twice in the result (the copies @c leave/@c back and @c enter/@c exit).
///     The handles facing the cut are zeroed, so both crossings of the cut are straight segments
///     (VectorPath() draws a lineTo when both inner handles of a segment are null). The handles
///     facing away from the cut are kept, so the outline's own curves are untouched.
///
/// A segment walked in both directions encloses zero area and flips the crossing parity twice, so
/// under the odd-even rule the cut is invisible whatever the loops' orientation: a loop inside
/// @p into becomes a hole, a loop outside it a separate filled part. A stroke WOULD draw the cut,
/// which is why AddFilledShape() gives the shape no pen. The first loop (empty @p into) simply
/// becomes the list.
static void BridgeLoop(QList<VectorNode> &into, const QList<VectorNode> &loop)
{
    if(into.isEmpty()){
        into = loop;
        return;
    }
    // nearest pair of anchors: into[at] (A) and loop[from] (B)
    int at = 0, from = 0;
    qreal best = std::numeric_limits<qreal>::max();
    for(int i = 0; i < into.size(); i++)
        for(int j = 0; j < loop.size(); j++){
            const QPointF d = into[i].pos - loop[j].pos;
            if(QPointF::dotProduct(d, d) < best){
                best = QPointF::dotProduct(d, d);
                at = i;
                from = j;
            }
        }
    // A leaves along the cut (no outgoing handle), B is entered from it (no incoming handle);
    // on the way back B leaves (no outgoing handle) and A is re-entered (no incoming handle)
    VectorNode leave = into[at], back = into[at], enter = loop[from], exit = loop[from];
    leave.out_handle = QPointF();
    back.in_handle = QPointF();
    enter.in_handle = QPointF();
    exit.out_handle = QPointF();
    // into[0..at-1], A, B, the rest of the loop in order (wrapping past its end), B again, A again,
    // into[at+1..]
    QList<VectorNode> spliced = into.mid(0, at);
    spliced << leave << enter;
    for(int k = 1; k < loop.size(); k++)
        spliced << loop[(from + k) % loop.size()];
    spliced << exit << back << into.mid(at + 1);
    into = spliced;
}

/// @brief Appends to @p shapes one closed, unstroked shape filled with @p colour whose outline is
///        every subpath of @p path (holes and separate parts bridged by BridgeLoop()).
/// @details Steps:
///  1. Split @p path into subpaths by walking its elements: a MoveTo starts a new subpath, a LineTo
///     appends a line, a CurveTo (always followed by its two data elements) appends one cubic.
///  2. Turn each subpath into anchors with PathNodes(), which is exact: the cubic control points
///     become the anchors' handles.
///  3. Skip subpaths with fewer than 3 anchors (they enclose no area) and BridgeLoop() the others
///     into one node list.
///  4. Append one closed, unstroked, solid-filled shape holding that list.
/// Nothing is appended when no subpath has 3 anchors. The anchors are @p path's (scene) space.
static void AddFilledShape(QList<VectorShape> &shapes, const QPainterPath &path, const QColor &colour,
                           const QString &name)
{
    // step 1: split into subpaths
    QList<QPainterPath> subpaths;
    for(int i = 0; i < path.elementCount(); i++){
        const QPainterPath::Element e = path.elementAt(i);
        if(e.isMoveTo())
            subpaths << QPainterPath(e);
        else if(e.isLineTo())
            subpaths.last().lineTo(e);
        else{ // curveTo, followed by its 2 data elements
            subpaths.last().cubicTo(e, path.elementAt(i + 1), path.elementAt(i + 2));
            i += 2;
        }
    }
    // steps 2-3: anchors per subpath, each loop spliced into the shape's one contour
    VectorShape shape;
    for(const QPainterPath &sub : subpaths){
        bool closed;
        const QList<VectorNode> loop = PathNodes(sub, &closed);
        if(loop.size() >= 3)
            BridgeLoop(shape.nodes, loop);
    }
    if(shape.nodes.isEmpty())
        return;
    shape.name = name;
    shape.closed = true;
    shape.pen = QPen(Qt::NoPen); // a stroke would draw the bridges (the zero-width cuts of BridgeLoop())
    shape.brush = QBrush(colour);
    shapes << shape;
}

/// @brief Douglas-Peucker on the closed polygon @p poly with tolerance @p tolerance.
/// @details Ramer-Douglas-Peucker on a closed polygon. The classic algorithm needs two fixed
/// endpoints and a closed loop has none, so:
///  1. The loop is cut at vertex 0 and at the vertex farthest from it (both are always kept). That
///     gives two open chains, 0..farthest and farthest..n, over a copy of the polygon with its
///     first point appended at the end (index n), which closes the second chain.
///  2. For a span, the chord joins its two end vertices. The vertex with the largest perpendicular
///     distance to that chord is found; if the distance exceeds @p tolerance the vertex is kept and
///     the span is split there into two spans, otherwise every vertex between the ends is dropped.
///     A zero-length chord (both ends on the same point) has no direction, so the plain distance
///     to that point is used instead.
///  3. Spans wait on an explicit stack instead of recursing, because a long pixel staircase can
///     split thousands of levels deep.
/// The result is the kept vertices in their original order. Polygons under 4 vertices are returned
/// as they are. With a tolerance of 1 grid pixel (TracedShapes()) a staircase of pixel corners
/// becomes a straight diagonal.
static QPolygonF SimplifyLoop(const QPolygonF &poly, qreal tolerance)
{
    const int n = poly.size();
    if(n < 4)
        return poly;
    QPolygonF open = poly;
    open << poly.first();
    // second cut point: the vertex farthest from vertex 0
    int farthest = 0;
    for(int i = 1; i < n; i++)
        if(QLineF(poly[0], poly[i]).length() > QLineF(poly[0], poly[farthest]).length())
            farthest = i;
    QVector<bool> keep(n + 1, false);
    keep[0] = keep[farthest] = keep[n] = true;
    QVector<QPair<int, int>> todo = { {0, farthest}, {farthest, n} };
    while(!todo.isEmpty()){
        const QPair<int, int> span = todo.takeLast();
        const QLineF chord(open[span.first], open[span.second]);
        // vertex of the span farthest from its chord, and only if beyond the tolerance
        int worst = -1;
        qreal worst_d = tolerance;
        for(int i = span.first + 1; i < span.second; i++){
            const QPointF v = open[i] - chord.p1();
            // |cross(v, chord)| / |chord| is the perpendicular distance to the chord's line
            const qreal d = chord.length() > 0
                    ? qAbs(v.x() * chord.dy() - v.y() * chord.dx()) / chord.length()
                    : QLineF(chord.p1(), open[i]).length();
            if(d > worst_d){
                worst_d = d;
                worst = i;
            }
        }
        if(worst >= 0){
            keep[worst] = true;
            todo << qMakePair(span.first, worst) << qMakePair(worst, span.second);
        }
    }
    // index n is the copy of vertex 0, so only 0..n-1 are collected
    QPolygonF kept;
    for(int i = 0; i < n; i++)
        if(keep[i])
            kept << poly[i];
    return kept;
}

/// @brief The pixel-edge outlines of the pixels labelled @p k in @p label (@p w x @p h), corners only,
///        in pixel-grid coordinates.
/// @details Crack-following boundary tracing. The vertices are the pixel CORNERS, a lattice of
/// (@p w + 1) x (@p h + 1) points, and the edges run along the cracks between pixels.
///  1. Every side of a k pixel whose neighbour (or the image border) is not k becomes a directed
///     unit edge, oriented clockwise around the pixel on screen (y down), so the k pixel is always
///     on the edge's right. A side shared by two k pixels makes no edge, so only the boundary is
///     left.
///  2. Each lattice vertex has at most two outgoing edges (@c out0, @c out1 hold their indexes).
///     It has two only at a "saddle", where k pixels touch just by a corner.
///  3. The successor of an edge is the outgoing edge at its end point; at a saddle it is the one
///     that turns right (direction (-dy, dx) in y-down coordinates). Turning right keeps pixels
///     that touch only diagonally in separate loops and makes "successor" a bijection on the edges,
///     so following successors from any unused edge always returns to it: each cycle is one closed
///     loop. An outer boundary comes out clockwise on screen, a hole counter-clockwise.
///  4. Only the corners (vertices where the direction changes) are stored, so a straight run of
///     edges is one segment.
/// Time and memory are O(pixels).
static QList<QPolygonF> TraceLabelLoops(const QVector<int> &label, int w, int h, int k)
{
    struct Edge { QPoint a, dir; bool used; };
    QVector<Edge> edges;
    QVector<int> out0((w + 1) * (h + 1), -1), out1((w + 1) * (h + 1), -1);
    auto inside = [&](int x, int y){ return x >= 0 && y >= 0 && x < w && y < h && label[y * w + x] == k; };
    // registers an edge from lattice vertex a in direction dir under its start vertex
    auto add = [&](QPoint a, QPoint dir){
        const int v = a.y() * (w + 1) + a.x();
        (out0[v] < 0 ? out0[v] : out1[v]) = edges.size();
        edges.append({a, dir, false});
    };
    // step 1: one edge per exposed side, clockwise around the pixel: top goes right, right side
    // goes down, bottom goes left, left side goes up
    for(int y = 0; y < h; y++)
        for(int x = 0; x < w; x++){
            if(!inside(x, y))
                continue;
            if(!inside(x, y - 1)) add(QPoint(x, y), QPoint(1, 0));
            if(!inside(x + 1, y)) add(QPoint(x + 1, y), QPoint(0, 1));
            if(!inside(x, y + 1)) add(QPoint(x + 1, y + 1), QPoint(-1, 0));
            if(!inside(x - 1, y)) add(QPoint(x, y + 1), QPoint(0, -1));
        }
    // steps 2-4: every unused edge starts a loop that is followed until it comes back to a used edge
    // (its own start)
    QList<QPolygonF> loops;
    for(int first = 0; first < edges.size(); first++){
        if(edges[first].used)
            continue;
        QPolygonF loop;
        int e = first;
        while(!edges[e].used){
            edges[e].used = true;
            const QPoint end = edges[e].a + edges[e].dir;
            const int v = end.y() * (w + 1) + end.x();
            // out0 is the only outgoing edge, except at a saddle: there take the right turn
            int next = out0[v];
            const QPoint right(-edges[e].dir.y(), edges[e].dir.x());
            if(out1[v] >= 0 && edges[out1[v]].dir == right)
                next = out1[v];
            // the end point is a corner of the outline only when the direction changes there
            if(edges[next].dir != edges[e].dir)
                loop << QPointF(end);
            e = next;
        }
        loops << loop;
    }
    return loops;
}

/// @brief A drawing as vector shapes: its colours, one shape each (largest first, so at the bottom),
///        traced along the pixel edges and simplified.
/// @param image the drawing (a FREEHAND composite); pixels under half opacity are left out.
/// @param to_scene maps the image's pixel grid to the scene.
/// @param name format string with one @c %1, filled with the shape's 1-based position in the result.
/// @details Pipeline:
///  1. Convert to non-premultiplied ARGB32, so the colour of an antialiased pixel is its real
///     colour and not one darkened by its alpha.
///  2. Quantize the colours (a cheap popularity quantizer). A histogram over a 16x16x16 RGB grid
///     (top 4 bits per channel, 4096 bins) counts the pixels with alpha >= 128. The bins are sorted
///     by count and accepted greedily as palette colours (the bin's centre) when their squared RGB
///     distance to every colour already accepted is above 48^2, up to 16 colours. Near-duplicate
///     shades (antialiasing, brush jitter) therefore merge into the dominant colour.
///  3. A lookup table gives every used bin its nearest palette colour. Each pixel then gets that
///     colour's index as its label (-1 under half opacity, so it belongs to no shape) while the
///     label's pixel count, RGB sums and alpha histogram (votes) are accumulated.
///  4. The labels are sorted by pixel count, largest first: the largest colour ends up at index 0
///     of the layer list, which is painted first, i.e. at the bottom.
///  5. Per label: TraceLabelLoops(), then SimplifyLoop() with a tolerance of 1 grid pixel, then
///     loops whose shoelace sum (twice the area) is under 4, i.e. under 2 px^2, are dropped
///     (specks vanish and tiny holes fill in). The rest are mapped through @p to_scene and
///     collected as closed subpaths of one QPainterPath, which AddFilledShape() turns into one
///     shape (holes and separate parts bridged).
/// A shape's colour is the mean RGB of its pixels with the MOST COMMON alpha (the mode): the
/// antialiased rim would pull a mean alpha down and make a solid stroke slightly translucent.
///
/// ponytail: at most 16 colours, straight segments only, and each colour simplified on its own, so
/// two touching colours can leave a hairline gap between them; a gradient becomes bands. Fit curves
/// / share borders between colours if traced drawings need to look cleaner.
static QList<VectorShape> TracedShapes(const QImage &image, const QTransform &to_scene, const QString &name)
{
    const int MAX_COLOURS = 16, MIN_DISTANCE2 = 48 * 48;
    // step 1
    const QImage img = image.convertToFormat(QImage::Format_ARGB32);
    const int w = img.width(), h = img.height();
    // bin: the top 4 bits of each channel packed as 0xRGB; centre: the middle colour of a bin
    // (inverse of bin(), +8 is half a bin); distance2: squared RGB distance
    auto bin = [](QRgb c){ return (qRed(c) >> 4) << 8 | (qGreen(c) >> 4) << 4 | qBlue(c) >> 4; };
    auto centre = [](int b){ return QColor(((b >> 8) << 4) + 8, (((b >> 4) & 15) << 4) + 8, ((b & 15) << 4) + 8); };
    auto distance2 = [](const QColor &a, const QColor &b){
        const int dr = a.red() - b.red(), dg = a.green() - b.green(), db = a.blue() - b.blue();
        return dr * dr + dg * dg + db * db;
    };
    // step 2: histogram of the sufficiently opaque pixels
    QVector<int> histogram(4096, 0);
    for(int y = 0; y < h; y++){
        const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for(int x = 0; x < w; x++)
            if(qAlpha(row[x]) >= 128)
                histogram[bin(row[x])]++;
    }
    QVector<int> used_bins;
    for(int b = 0; b < 4096; b++)
        if(histogram[b] > 0)
            used_bins << b;
    // most popular bin first; the stable sort keeps equal counts in bin order, so the result is deterministic
    std::stable_sort(used_bins.begin(), used_bins.end(), [&](int a, int b){ return histogram[a] > histogram[b]; });
    // greedy palette: a bin becomes a colour unless an accepted colour is already within 48
    QList<QColor> palette;
    for(int b : used_bins){
        if(palette.size() == MAX_COLOURS)
            break;
        bool distinct = true;
        for(const QColor &c : palette)
            distinct = distinct && distance2(c, centre(b)) > MIN_DISTANCE2;
        if(distinct)
            palette << centre(b);
    }
    // step 3: bin -> index of the nearest palette colour (measured from the bin centre)
    QVector<int> nearest(4096, -1);
    for(int b : used_bins)
        for(int i = 0; i < palette.size(); i++)
            if(nearest[b] < 0 || distance2(palette[i], centre(b)) < distance2(palette[nearest[b]], centre(b)))
                nearest[b] = i;

    // label per pixel plus, per label: pixel count, alpha histogram and the RGB sums of the shape colour
    const int n = palette.size();
    QVector<int> label(w * h, -1), count(n, 0), alpha_votes(n * 256, 0);
    QVector<qint64> red(n, 0), green(n, 0), blue(n, 0);
    for(int y = 0; y < h; y++){
        const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for(int x = 0; x < w; x++){
            if(qAlpha(row[x]) < 128)
                continue;
            const int k = nearest[bin(row[x])];
            label[y * w + x] = k;
            count[k]++;
            alpha_votes[k * 256 + qAlpha(row[x])]++;
            red[k] += qRed(row[x]);
            green[k] += qGreen(row[x]);
            blue[k] += qBlue(row[x]);
        }
    }
    // step 4: labels by pixel count, largest first (so the first shape is the bottom layer)
    QVector<int> order;
    for(int k = 0; k < n; k++)
        order << k;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b){ return count[a] > count[b]; });
    // step 5: one shape per label
    QList<VectorShape> shapes;
    for(int k : order){
        if(count[k] == 0)
            continue;
        QPainterPath outline;
        for(const QPolygonF &loop : TraceLabelLoops(label, w, h, k)){
            const QPolygonF simple = SimplifyLoop(loop, 1.0);
            // shoelace sum = twice the signed area (the sign is the loop's orientation, ignored
            // here), so `< 4` means under 2 px^2: specks are dropped (a hole that small fills in)
            qreal area = 0;
            for(int i = 0; i < simple.size(); i++){
                const QPointF &p = simple[i], &q = simple[(i + 1) % simple.size()];
                area += p.x() * q.y() - q.x() * p.y();
            }
            if(simple.size() < 3 || qAbs(area) < 4)
                continue;
            outline.addPolygon(to_scene.map(simple));
            outline.closeSubpath();
        }
        // mode of the alpha votes (only alpha >= 128 was ever counted)
        int alpha = 255;
        for(int a = 128; a < 256; a++)
            if(alpha_votes[k * 256 + a] > alpha_votes[k * 256 + alpha])
                alpha = a;
        AddFilledShape(shapes, outline, QColor(red[k] / count[k], green[k] / count[k], blue[k] / count[k], alpha),
                       name.arg(shapes.size() + 1));
    }
    return shapes;
}

/**
 * @details Called by the "Convert to" row of the advanced panels (Widget's ctor, moved
 * between panels by Animation::UpdateTab()). Destructive on purpose (spec): everything only
 * the old type reads is dropped before the new type is seeded, so nothing stale can resurface
 * if the stick is later converted back. These keep what is drawn (spec): IMAGE <-> FREEHAND
 * keep the pixels and their placement, LINE / POLYGON -> VECTOR become one shape layer, TEXT ->
 * VECTOR one filled shape per glyph and FREEHAND -> VECTOR one traced shape per colour.
 */
void MyView::ConvertStick(StickData *stick, int new_type, const QImage &image,
                          const QString &image_name, const QString &text)
{
    if(stick == nullptr || stick->stick_type == new_type)
        return;
    if(draw_mode)
        ExitDrawMode(); // finalize the canvas before the snapshot
    ExitVectorMode();
    StoreUndo();

    // IMAGE and FREEHAND paint stick_img the same way (CalcImgSize(), img_offset, img_angle_offset):
    // keeping it and that placement keeps the picture where it is. A FREEHAND's stick_img is its
    // composite, so an IMAGE gets what was shown (visible layers, masks; the morph pose is dropped).
    // stick_img is null only in a record from a corrupt file: that one converts like any other type
    const bool keep_pixels = stick->IsImageType() && stick->stick_img != nullptr
            && (new_type == StickData::IMAGE || new_type == StickData::FREEHAND);
    // LINE / POLYGON -> VECTOR: the drawn outline, in SCENE space (the polygon's rounded corners
    // are measured there), becomes the one shape; it is mapped into the new frame below
    VectorShape drawn_shape;
    if(new_type == StickData::VECTOR
            && (stick->stick_type == StickData::LINE || stick->stick_type == StickData::POLYGON)){
        QPainterPath outline;
        if(stick->stick_type == StickData::LINE){
            const QLineF drawn = stick->DrawnLine();
            outline.moveTo(drawn.p1());
            outline.lineTo(drawn.p2());
            drawn_shape.name = tr("Line");
            drawn_shape.brush = Qt::NoBrush; // an open shape is filled as if closed: a line had no fill
        }
        else{
            QPolygonF verts;
            for(const QPointF &pt : stick->polygon_points)
                verts << stick->PolygonTransform().map(pt);
            outline = CurvedPath(verts, stick->vertex_curvatures, true);
            drawn_shape.name = tr("Polygon");
            drawn_shape.brush = stick->brush;
        }
        drawn_shape.nodes = PathNodes(outline, &drawn_shape.closed);
        drawn_shape.pen = stick->pen;
        drawn_shape.brush_follows_stick = stick->brush_follows_stick;
        drawn_shape.texture_tiled = stick->texture_tiled;
        drawn_shape.stroke_brush = stick->stroke_brush;
    }
    QList<VectorShape> drawn_shapes;
    if(drawn_shape.nodes.size() >= 2)
        drawn_shapes << drawn_shape;
    // TEXT -> VECTOR: one filled shape per glyph outline (TextGlyphOutlines()), in the text colour
    // (the pen's), so each letter becomes one layer; a glyph's counters (the hole of an "o") are
    // bridged into its shape by AddFilledShape(). Like the LINE / POLYGON case above, the shapes are
    // built in SCENE space and BEFORE the "whatever only the source type can read is lost" block
    // below: TextGlyphOutlines() reads the text and TextFrame()'s img_offset / img_angle_offset,
    // which that block wipes. They are mapped into the new VECTOR frame (inverse of the new
    // PolygonTransform()) in the VECTOR case of the switch further down.
    if(new_type == StickData::VECTOR && stick->stick_type == StickData::TEXT){
        const QList<QPainterPath> glyphs = TextGlyphOutlines(stick);
        for(const QPainterPath &glyph : glyphs)
            AddFilledShape(drawn_shapes, glyph, stick->pen.color(), tr("Letter %1").arg(drawn_shapes.size() + 1));
    }
    // FREEHAND -> VECTOR: the composite stick_img (visible layers with their masks; the rest pose,
    // as for FREEHAND -> IMAGE) traced into one shape per colour. It also has to run before the wipe
    // below, which wipes the placement (img_offset / img_angle_offset) that FreehandGridToScene()
    // uses to map grid pixels to scene space. That map comes from the view: without one nothing is
    // traced and the stick becomes an empty vector stick.
    if(new_type == StickData::VECTOR && stick->stick_type == StickData::FREEHAND
            && stick->stick_img != nullptr && stick->view != nullptr)
        drawn_shapes = TracedShapes(*stick->stick_img, stick->view->FreehandGridToScene(), tr("Colour %1"));

    // --- whatever only the source type can read is lost ---
    if(stick->view){
        stick->view->selected_vertices.clear();
        stick->view->ClearPolygonPreview();
        stick->view->selected_vector_nodes.clear();
    }
    if(!keep_pixels){
        qDeleteAll(stick->stick_img_list);
        stick->stick_img_list.clear();
        stick->img_name_list.clear();
        stick->stick_img = nullptr;
    }
    stick->polygon_points.clear();
    stick->vertex_widths.clear();
    stick->vertex_curvatures.clear();
    stick->vertex_parents.clear();
    stick->vertex_caps.clear();
    stick->vector_shapes.clear();
    stick->freehand_layers.clear();
    stick->freehand_grid = QSize();
    stick->morph_vertices.clear();
    stick->text.clear();
    if(!keep_pixels){
        stick->img_offset = QPointF(0, 0);
        stick->img_angle_offset = 0;
        stick->img_w_scale = 1;
        stick->img_h_scale = 1;
    }
    poly_session_active = false;

    // --- the new type is born as DrawCmd() would make it; endpoints, IK, pen and brush stay ---
    stick->stick_type = new_type;
    if(!keep_pixels)
        stick->img_angle = -atan2(stick->my_line.dx(), stick->my_line.dy())*180/M_PI;
    switch(new_type){
    case StickData::RECT:
        stick->img_w_scale = advanced_rect_slider->value();
        break;
    case StickData::TAPER:
    case StickData::TRAPEZOID:
        stick->img_h_scale = taper_h_slider->value();
        stick->img_w_scale = taper_w_slider->value();
        break;
    case StickData::POLYGON:
        // a polygon without vertices is invisible: it is born as a rhombus passing through both
        // endpoints (normalized local frame, +y along the stick: P1 = (0,0), P2 = (0,1))
        stick->polygon_points = { QPointF(0, 0), QPointF(0.25, 0.5), QPointF(0, 1), QPointF(-0.25, 0.5) };
        break;
    case StickData::MULTILINE:
        stick->vertex_widths << stick->pen.widthF() << stick->pen.widthF();
        stick->vertex_curvatures << 0.0f << 0.0f;
        break;
    case StickData::IMAGE:
        if(!keep_pixels) // from FREEHAND, its composite is already the one image
            stick->SetSingleImage(image, image_name);
        if(stick->view)
            stick->view->img_rect = CalcImgRect(stick->my_line, stick->stick_img->size());
        break;
    case StickData::TEXT:
        stick->text = text;
        break;
    case StickData::VECTOR:
        // the frame is the new one (placement reset above), so the scene outline is mapped into it
        for(const VectorShape &shape : drawn_shapes)
            stick->vector_shapes << MapShape(shape, stick->PolygonTransform().inverted());
        if(!drawn_shapes.isEmpty())
            my_animation->vector_shape_row = 0; // the panel's current layer, as SwitchVectorStick() sets it
        break;
    default: // LINE, CIRCLE, FREEHAND (EnterDrawMode gives it the canvas, below; an IMAGE's
             // pixels become its one layer there)
        break;
    }

    if(stick->view)
        stick->view->Refresh(0);
    my_animation->UpdateTab(new_type);
    my_animation->UpdateSelection(stick);
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig != nullptr){
        fig->UpdateIcon();
        if(fig->linked_item)
            fig->linked_item->setIcon(*fig->stick_figure_icon);
    }
    my_animation->current_frame->UpdateIcon();
    if(new_type == StickData::FREEHAND)
        EnterDrawMode(stick, false); // the StoreUndo() above already covers the session
}

/**
 * @details handle_size is in screen pixels: converted to scene units, the snap radius
 * of vertices and edges stays perceptually constant at every zoom.
 */
float MyView::PolyPickRadius()
{
    return QLineF(mapToScene(QPoint(0,0)), mapToScene(QPoint(handle_size,0))).length();
}

/**
 * @details Ends the point-adding session (Enter/Esc/double click/close-click/tool
 * change all route here). Clears the flags and every polygon's next-vertex preview in
 * the frame — the preview is view-only state, so nothing here touches the model.
 */
void MyView::FinishPolygonSession()
{
    poly_session_active = false;
    poly_session_extends = false;
    poly_branch_from = -1;
    // the null-check is needed: ChangeTool() calls here on every SetTool(), even before
    // the first frame exists (test fixture / startup)
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks){
        if(IsVertexStick(s) && s->view)
            s->view->ClearPolygonPreview();
    }
}

/**
 * @details Clicking anywhere without Ctrl, or leaving the tool, drops the whole vertex
 * multi-selection (per spec). Iterates the frame instead of remembering which sticks
 * held a selection, for the same no-stored-pointer reason as PolySessionStick().
 */
void MyView::DeselectAllVertices()
{
    // see FinishPolygonSession() for the null-check on current_frame
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks){
        if(IsVertexStick(s) && s->view && !s->view->selected_vertices.isEmpty()){
            s->view->selected_vertices.clear();
            s->view->Refresh(0);
        }
    }
    ClearVectorSelections(); // the vector anchors follow the same rule
}

/**
 * @details Scans every polygon in the frame and keeps the vertex nearest to the click,
 * accepting it only within PolyPickRadius() — the "on top or very nearby" of the spec.
 */
StickData *MyView::FindPolygonVertex(const QPointF &scene_pos, int *vertex_idx, qint32 type_filter)
{
    *vertex_idx = -1;
    if(my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    float radius = PolyPickRadius();
    StickData *best = nullptr;
    float best_dist = 0;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks){
        if(!IsVertexStick(s) || !s->view || (type_filter >= 0 && s->stick_type != type_filter))
            continue;
        float dist = 0;
        int idx = s->view->SelectPolygonPoint(scene_pos, &dist);
        if(idx >= 0 && dist <= radius && (best == nullptr || dist < best_dist)){
            best = s;
            best_dist = dist;
            *vertex_idx = idx;
        }
    }
    return best;
}

/**
 * @details Edge-proximity counterpart of FindPolygonVertex(): identifies the polygon or
 * multiline (type_filter) a DRAWPOLY/DRAWMULTI click wants to extend, and where the new
 * vertex slots in on that edge.
 */
StickData *MyView::FindPolygonEdge(const QPointF &scene_pos, int *insert_idx, qint32 type_filter)
{
    *insert_idx = -1;
    if(my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    float radius = PolyPickRadius();
    StickData *best = nullptr;
    float best_dist = 0;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks){
        if(!IsVertexStick(s) || !s->view || (type_filter >= 0 && s->stick_type != type_filter)
                || s->view->SceneVertices().length() < 2)
            continue;
        float dist = 0;
        int idx = s->view->NearestEdgeInsertIndex(scene_pos, &dist);
        if(idx >= 0 && dist <= radius && (best == nullptr || dist < best_dist)){
            best = s;
            best_dist = dist;
            *insert_idx = idx;
        }
    }
    return best;
}

// --------------------------------------------------------------------- DRAW_IK ----

/**
 * @details Mirrors PolySessionStick()'s no-stored-pointer approach: "pending" means
 * ik_drawing is true AND CurrentStick() is already IK_START (set at the first click,
 * see the DRAW_IK case of mousePressEvent) but has no target yet, i.e. the second
 * click hasn't committed a chain. An undo/frame-switch mid-gesture simply makes this
 * return nullptr instead of a dangling pointer.
 */
StickData *MyView::IkPendingStart()
{
    if(!ik_drawing || my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    StickData *cs = my_animation->CurrentFrame()->CurrentStick();
    if(cs != nullptr && cs->ik_role == StickData::IK_START && cs->ik_target == nullptr)
        return cs;
    return nullptr;
}

/// @details The same test drawForeground() applies before painting a marker.
bool MyView::FrameHasIkChain() const
{
    if(my_animation == nullptr || my_animation->current_frame == nullptr)
        return false;
    for(StickFigure *S : my_animation->current_frame->stick_figures)
        for(StickData *s : S->stick_list)
            if(s->IsIkStart() && s->ik_target != nullptr)
                return true;
    return false;
}

/**
 * @brief Repaints the overlay region so the IK chain markers (drawForeground) refresh.
 * @details The markers are painted in drawForeground(), which runs on every viewport paint, so
 * this only matters when nothing but StickData geometry changed (e.g. a FABRIK drag). Also
 * called by the IK-properties toggle in widget.cpp.
 */
void MyView::UpdateIkOverlay()
{
    // the markers are drawn in drawForeground(); here it is enough to repaint the overlay
    // region (UpdateOverlay()) for the cases where only the data geometry changed (e.g. a
    // FABRIK drag) without otherwise dirtying the viewport
    UpdateOverlay();
}

/// @details Mirrors what drawForeground() paints outside draw mode, piece by piece; of the draw-mode
/// overlays only the brush silhouette is here, the callers of the others repaint the whole viewport.
QRectF MyView::OverlayBounds() const
{
    QPolygonF points;
    if(my_animation == nullptr || my_animation->current_frame == nullptr)
        return QRectF();
    for(StickFigure *S : my_animation->current_frame->stick_figures)
        for(StickData *s : S->stick_list)
            if(s->IsIkStart() && s->ik_target != nullptr)
                points << s->my_line.p1() << s->ik_target->my_line.p2();
    points << vec_lasso;
    if(band_dragging && band_is_lasso)
        points << band_poly;
    QPointF box[9];
    if(VectorTransformHandles(box))
        for(const QPointF &p : box) points << p;
    if(SelectionHandlesActive()){
        SelectionHandles(box);
        for(const QPointF &p : box) points << p;
    }
    QPointF a, b;
    if(DisplaceHandles(&a, &b))
        points << a << b;
    for(bool for_fill : { true, false })
        if(TextureArrowPoints(for_fill, &a, &b))
            points << a << b;
    if(draw_mode && draw_adjusting){
        // 0.75 of the diameter: half the diagonal of the dab's square, whatever its angle
        const double r = draw_brush_size * (draw_pressure_size ? PressureFactor() : 1.0) * 0.75 + 1;
        const QPointF c = draw_disp_inv.map(starting_coord);
        points << draw_disp.map(QPolygonF(QRectF(c - QPointF(r, r), c + QPointF(r, r))));
    }
    if(points.isEmpty())
        return QRectF();
    const double m = handle_size * 1.5; // the IK cross is handle_size * 1.1 in scene units
    return points.boundingRect().adjusted(-m, -m, m, m);
}

/// @details Repaints only where the overlay was last painted and where it is now: a full viewport
/// update per mouse move repainted every item and recomposed every layer effect.
void MyView::UpdateOverlay()
{
    if(viewport() == nullptr)
        return;
    const QRectF now = OverlayBounds();
    QRectF dirty = now | last_overlay_bounds;
    last_overlay_bounds = now;
    if(dirty.isEmpty())
        return;
    const int pad = handle_size + 4; // screen-constant handles, cosmetic pens
    viewport()->update(mapFromScene(dirty).boundingRect().adjusted(-pad, -pad, pad, pad));
}

/**
 * @brief Paints the interactive-only overlays on top of the scene: IK chain markers, the pixel
 *        selection gizmo, the transformation box, the texture arrows and the vector tool overlays.
 * @details Lives in the view's foreground, not in scene items, so exports, icons and onion skins
 * (which render a separate scene) never see it and it repaints with the viewport for free.
 */
void MyView::drawForeground(QPainter *painter, const QRectF &rect)
{
    QGraphicsView::drawForeground(painter, rect);
    if(my_animation == nullptr || my_animation->current_frame == nullptr)
        return;
    last_overlay_bounds = OverlayBounds(); // what UpdateOverlay() must erase next time
    // IK chain markers: like the handles, always visible in the editor and NEVER in
    // exports/renders (which draw a separate render scene, not this view). Drawn here (the
    // view's foreground) instead of with a scene item, so they are as reliable as the handles:
    // redrawn on every repaint, for EVERY chain, with no lazy item to create/update.
    painter->save();
    for(StickFigure *S : my_animation->current_frame->stick_figures){
        if(S == nullptr) continue;
        for(StickData *s : S->stick_list){
            if(!s->IsIkStart() || s->ik_target == nullptr)
                continue;
            QPointF target_pos = s->ik_target->my_line.p2();
            QPen line_pen(Qt::black, 1, Qt::DotLine);
            line_pen.setCosmetic(true); // constant width at any zoom, like the handles
            painter->setPen(line_pen);
            painter->drawLine(s->my_line.p1(), target_pos);
            // red = active, blue = active and independent of the master, grey = off
            const QColor cross_colour = s->ik_target->ik_role == StickData::IK_TARGET_OFF ? QColor(130, 130, 130)
                    : s->ik_target->IsIkIndependent() ? QColor(30, 90, 220)
                    : QColor(220, 30, 30);
            float sz = handle_size * 1.1f; // extent in scene units (scales like the handles)
            QPen cross_pen(cross_colour, 2.5);
            cross_pen.setCosmetic(true);
            painter->setPen(cross_pen);
            painter->drawLine(target_pos + QPointF(-sz, -sz), target_pos + QPointF(sz, sz));
            painter->drawLine(target_pos + QPointF(sz, -sz), target_pos + QPointF(-sz, sz));
        }
    }
    painter->restore();

    // --- draw mode's rectangle/ellipse being dragged (stamped with the brush at release) ---
    if(draw_mode && draw_shaping){
        painter->save();
        QPen live(QColor(0, 120, 255), 1, Qt::DashLine); live.setCosmetic(true);
        painter->setPen(live); painter->setBrush(Qt::NoBrush);
        const QRectF box = QRectF(starting_coord, coord).normalized();
        if(draw_tool == DT_ELLIPSE)
            painter->drawEllipse(box);
        else
            painter->drawRect(box);
        painter->restore();
    }

    // --- draw mode's brush size (Ctrl) or opacity (Alt) being dragged: the tip as it would be stamped at the press ---
    if(draw_mode && draw_adjusting){
        BrushStroke tip = DrawBrush();
        tip.color = QColor(0, 120, 255);
        tip.size_jitter = tip.angle_jitter = 0;
        qreal dab_opacity = 1.0;
        const QImage dab = BrushDab(tip, draw_pressure_size ? PressureFactor() : 1.0,
                                    draw_pressure_opacity ? PressureFactor() : 1.0, &dab_opacity);
        const QPointF top_left = draw_disp_inv.map(starting_coord) - QPointF(dab.width()/2.0, dab.height()/2.0);
        painter->save();
        painter->setTransform(QTransform::fromTranslate(top_left.x(), top_left.y()) * draw_disp, true);
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        painter->setOpacity(draw_adjusting == ADJUST_OPACITY ? dab_opacity : 0.5);
        painter->drawImage(0, 0, dab);
        // the tip's edge pixels (those with a neighbour outside it), black in a white rim: readable over any drawing
        painter->setOpacity(1.0);
        const QRegion shape(QBitmap::fromImage(dab.createAlphaMask()));
        const QRegion edge = shape - (shape.translated(1, 0) & shape.translated(-1, 0)
                                      & shape.translated(0, 1) & shape.translated(0, -1));
        for(QPen pen : { QPen(Qt::white, 3), QPen(Qt::black, 1) }){
            pen.setCosmetic(true);
            painter->setPen(pen);
            painter->setBrush(pen.color());
            painter->drawRects(edge.begin(), edge.rectCount());
        }
        painter->restore();
    }

    // --- draw mode's pixel selection: floating pixels + marquee + gizmo ---------------
    if(draw_mode && draw_canvas &&
       (!draw_selection.isEmpty() || draw_sel_gesture == 1 || draw_sel_gesture == 2 || draw_sel_gesture == 6)){
        painter->save();
        QPointF half(draw_canvas->width()/2.0, draw_canvas->height()/2.0);
        // draw_canvas pixels are addressed from its top-left corner, but draw_disp (the same
        // scene<->canvas map paint() uses) is built around the canvas's centre; fromTranslate()
        // re-centres a pixel coordinate first, then draw_disp places it in the scene, so this
        // overlay lands exactly on top of whatever paint() already drew for the canvas.
        QTransform pix_to_scene = QTransform::fromTranslate(-half.x(), -half.y()) * draw_disp;

        // 1) transformed floating pixels (shows what the gizmo is currently dragging)
        if(draw_float_active && !draw_float.isNull()){
            painter->save();
            // Chains all three mappings the float needs in one QTransform: float-local pixel
            // (0,0) -> its canvas position (fromTranslate to bounds.topLeft()) -> the live
            // rotate/scale/move (PixelGizmo()) -> scene coordinates (pix_to_scene), each stage
            // applied left-to-right per QTransform::operator*'s point-then-matrix convention.
            QTransform m = QTransform::fromTranslate(draw_sel_bounds.left(), draw_sel_bounds.top())
                         * PixelGizmo() * pix_to_scene;
            painter->setTransform(m, true);
            painter->setRenderHint(QPainter::SmoothPixmapTransform);
            painter->drawImage(0, 0, draw_float);
            painter->restore();
        }

        // 2) preview of the gesture in progress (rectangle or lasso)
        QPen live(QColor(0, 120, 255), 1, Qt::DashLine); live.setCosmetic(true);
        painter->setPen(live); painter->setBrush(Qt::NoBrush);
        if(draw_sel_gesture == 1 && draw_lasso.size() == 2){
            painter->drawRect(QRectF(CanvasToScene(draw_lasso[0]), CanvasToScene(draw_lasso[1])));
        } else if(draw_sel_gesture == 2 && draw_lasso.size() >= 2){
            QPolygonF poly;
            for(const QPointF &p : draw_lasso) poly << CanvasToScene(p);
            painter->drawPolyline(poly);
        } else if(draw_sel_gesture == 6 && !draw_lasso.isEmpty()){
            QPolygonF poly;                             // committed vertices + live edge to the cursor
            for(const QPointF &p : draw_lasso) poly << CanvasToScene(p);
            poly << coord;
            painter->drawPolyline(poly);
        }

        // 3) selection marquee (white+black dashes stay visible over any background)
        if(!draw_selection.isEmpty()){
            // QRegion stores an irregular shape as a set of horizontal scanline rectangles;
            // QPainterPath::addRegion() (Qt) adds every one of those rectangles as its own
            // subpath, so for a lasso (many thin strips) their shared internal edges would
            // otherwise draw as a "scribble" of extra lines. QPainterPath::simplified() (Qt)
            // merges overlapping subpaths into just the outer silhouette (a no-op for a plain
            // rectangle selection, which is already a single subpath).
            QPainterPath ants; ants.addRegion(draw_selection);
            ants = ants.simplified();
            // canvas-pixel path -> scene coordinates, through the gizmo so it follows the moved pixels
            ants = (PixelGizmo() * pix_to_scene).map(ants);
            QPen white(Qt::white, 1); white.setCosmetic(true);
            painter->setPen(white); painter->drawPath(ants);
            QPen black(Qt::black, 1, Qt::DashLine); black.setCosmetic(true);
            painter->setPen(black); painter->drawPath(ants);

            // 4) gizmo box + handles, only with the transform tool: the pixel box turns with the
            // gizmo, so it draws its own outline too (draw_outline=true). Handles in scene coordinates.
            if(draw_tool == DT_TRANSFORM){
                QPointF h[9]; GizmoHandles(h);
                QPointF hs[9]; for(int i = 0; i < 9; i++) hs[i] = CanvasToScene(h[i]);
                DrawTransformHandles(painter, hs, true);
            }
        }
        painter->restore();
    }

    // --- vector anchor lasso in progress (dashed trace) --------------------------------
    if(vec_gesture == VG_LASSO && vec_lasso.size() >= 2){
        painter->save();
        QPen lasso_pen(QColor(0, 120, 255), 1, Qt::DashLine);
        lasso_pen.setCosmetic(true);
        painter->setPen(lasso_pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPolyline(vec_lasso);
        painter->restore();
    }

    // --- the vector Transform tool's box around the selected anchors: the figure box's look,
    // outline included (no scene item draws this one) ----------------------------------
    QPointF vector_box[9];
    if(VectorTransformHandles(vector_box)){
        painter->save();
        DrawTransformHandles(painter, vector_box, true);
        painter->restore();
    }

    // --- figure selection lasso in progress (dotted trace) ----------------------------
    if(band_dragging && band_is_lasso && band_poly.size() >= 2){
        painter->save();
        QPen bp(QColor(200, 200, 200), 0); bp.setStyle(Qt::DotLine); // same style as the rectangle
        painter->setPen(bp); painter->setBrush(Qt::NoBrush);
        painter->drawPolyline(band_poly);
        painter->restore();
    }

    // --- the figure selection's transformation box: 8 scale handles + a rotation knob (the
    // pixel selection gizmo's style). The box (light blue rectangle) and the pivot (small
    // circle) stay drawn by UpdateSelectionDecorations' scene items; only the grabbable handles
    // are added here.
    if(SelectionHandlesActive()){
        painter->save();
        // draw_outline=false: the figure box's outline is already the selection_bbox scene item
        QPointF h[9]; SelectionHandles(h);
        DrawTransformHandles(painter, h, false);
        // ALL the selection's stick handles (the green master included) stay ABOVE the
        // transformation box and its coinciding scale handle (spec): redrawn here in the
        // foreground AFTER the box handles, copying their scene items' real look (rect/pen/brush,
        // so the right colour and selection state). The handles are in scene coordinates
        // (absolute setRect, no setPos), like this painter. Two passes: stick_list's order
        // ignores the handles' z, and the red handle of a stick born at the master's origin
        // covered the green one (z 101), which therefore goes last, above every other of the figure.
        for(bool top : { false, true })
            for(StickFigure *S : SelectedFigures())
                for(StickData *s : S->stick_list){
                    if(!s->view) continue;
                    for(int k = 0; k < 2; k++){
                        QGraphicsEllipseItem *hnd = s->view->stick_handle[k];
                        if(hnd && hnd->isVisible() && (hnd->zValue() > 100) == top){
                            painter->setPen(hnd->pen());
                            painter->setBrush(hnd->brush());
                            painter->drawEllipse(hnd->rect());
                        }
                    }
                }
        painter->restore();
    }

    // --- the DISPLACE tool's handles: the drawn centre (a square, to move the shape) and the
    // knob on its stem (to turn it about that centre), in the transformation box's style ----
    QPointF displace_centre_at, displace_knob_at;
    if(DisplaceHandles(&displace_centre_at, &displace_knob_at)){
        painter->save();
        QPen outline(QColor(0, 120, 255), 1);
        outline.setCosmetic(true);
        painter->setPen(outline);
        painter->drawLine(displace_centre_at, displace_knob_at);
        const double hz = PolyPickRadius() * 0.6; // half a handle, screen-constant
        painter->setBrush(Qt::white);
        painter->drawRect(QRectF(displace_centre_at.x() - hz, displace_centre_at.y() - hz, 2*hz, 2*hz));
        painter->drawEllipse(displace_knob_at, hz, hz);
        painter->restore();
    }

    // --- texture arrows: up to two (fill and border), drawn LAST so they stay above the
    // transformation box, consistently with being grabbed last. Distinct colours because the two
    // arrows overlap exactly while their textures have the same transform.
    for(bool for_fill : { true, false }){
        QPointF tail, tip;
        if(!TextureArrowPoints(for_fill, &tail, &tip))
            continue;
        painter->save();
        const QColor color = for_fill ? QColor(230, 130, 0) : QColor(150, 60, 200);
        QPen shaft(color, 2); shaft.setCosmetic(true); // constant width at any zoom
        painter->setPen(shaft);
        painter->setBrush(Qt::NoBrush);
        painter->drawLine(tail, tip);
        const double hz = PolyPickRadius() * 0.7;
        // tail: hollow circle (= the offset, dragged to move the texture)
        painter->drawEllipse(tail, hz, hz);
        // tip: filled triangle along the arrow (= angle and scale together)
        QLineF axis(tail, tip);
        if(axis.length() > 1e-6){
            const QPointF dir = (tip - tail) / axis.length();
            const QPointF normal(-dir.y(), dir.x());
            QPolygonF head;
            head << tip
                 << tip - dir * (hz * 3.0) + normal * hz
                 << tip - dir * (hz * 3.0) - normal * hz;
            painter->setBrush(color);
            painter->drawPolygon(head);
        }
        painter->restore();
    }
}

/**
 * @brief Removes the two transient DRAW_IK preview items (dotted line and cross), if present.
 * @details They are the only scene items of a chain that is not committed yet, so they must be
 * deleted explicitly when the gesture ends or is cancelled; the pointers are nulled so a second
 * call is harmless.
 */
void MyView::ClearIkPreviewItems()
{
    if(ik_preview_line != nullptr){
        scene()->removeItem(ik_preview_line);
        delete ik_preview_line;
        ik_preview_line = nullptr;
    }
    if(ik_preview_cross != nullptr){
        scene()->removeItem(ik_preview_cross);
        delete ik_preview_cross;
        ik_preview_cross = nullptr;
    }
}

/**
 * @brief Aborts an in-progress IK chain: the pending start goes back to IK_NONE and the
 *        session state and previews are cleared.
 * @details Esc and ChangeTool() both route here. Resetting the role unconditionally is safe
 * because FindIkStartCandidate() only lets IK_NONE sticks become a pending start.
 */
void MyView::CancelIkDrawing()
{
    StickData *pending = IkPendingStart();
    if(pending != nullptr){
        // unconditionally safe: FindIkStartCandidate() only admits sticks with
        // ik_role already NONE at the first click, so this can never "steal" a role
        // the stick legitimately had for another chain (see the spec: "unless it
        // already had another ik chain" — with this eligibility rule that clause
        // is never reachable)
        pending->ik_role = StickData::IK_NONE;
        if(pending->view)
            pending->view->Refresh(0);
    }
    ik_drawing = false;
    ClearIkPreviewItems();
}

/**
 * @brief Finds the stick whose start handle (P1) is within the pick radius, among those eligible
 *        to begin a NEW chain.
 * @details Eligible means ik_role == IK_NONE and at least one child. On a tie (coincident P1s,
 * typical of a stepchild sharing its parent's origin) the stepchild wins, otherwise the master
 * would always take the shared handle and a chain from a stepchild could never be started.
 */
StickData *MyView::FindIkStartCandidate(StickFigure *figure, const QPointF &scene_pos)
{
    if(figure == nullptr) return nullptr;
    float radius = PolyPickRadius();
    StickData *best = nullptr;
    float best_dist = 0;
    for(StickData *s : figure->stick_list){
        if(s->ik_role != StickData::IK_NONE || s->children.isEmpty())
            continue;
        float dist = QLineF(scene_pos, s->my_line.p1()).length();
        if(dist > radius)
            continue;
        if(best == nullptr){ best = s; best_dist = dist; continue; }
        // the closer wins; on a TIE (coincident P1s — a stepchild shares the origin
        // of its parent, typically the master) the stepchild is preferred, otherwise
        // the master always won the tie on the shared handle and a chain derived from
        // a stepchild could never be started: the target was not selectable
        const float EPS = 0.5f;
        if(dist < best_dist - EPS)
            { best = s; best_dist = dist; }
        else if(dist <= best_dist + EPS && s->stepchild && !best->stepchild)
            { best = s; best_dist = dist; }
    }
    return best;
}

/**
 * @brief Finds an already committed chain target (either polarity) whose end handle (P2) is
 *        within the pick radius.
 * @details Used by the DRAW_IK press to toggle a target on/off or, with Alt, delete its chain,
 * before a new chain is considered.
 */
StickData *MyView::FindIkTargetHandle(StickFigure *figure, const QPointF &scene_pos)
{
    if(figure == nullptr) return nullptr;
    float radius = PolyPickRadius();
    StickData *best = nullptr;
    float best_dist = 0;
    for(StickData *s : figure->stick_list){
        if(!s->IsIkTarget())
            continue;
        float dist = QLineF(scene_pos, s->my_line.p2()).length();
        if(dist <= radius && (best == nullptr || dist < best_dist)){
            best = s;
            best_dist = dist;
        }
    }
    return best;
}

/**
 * @brief Walks up from @p target and returns the chain start anchored at @p anchor_p1 that the
 *        target is reachable from.
 * @details The path must be geometrically continuous (each link's P1 on its parent's P2, which
 * FABRIK assumes). When several limbs share the start anchor, the clicked target's branch picks
 * the start, not the first click's arbitrary tie-break.
 */
StickData *MyView::ResolveIkStartForTarget(StickData *target, const QPointF &anchor_p1, StickData *provisional_start)
{
    if(target == nullptr) return nullptr;
    float radius = PolyPickRadius();
    // walk toward the root; `child` is the link below `cur` on the path to the target
    StickData *child = target;
    for(StickData *cur = target->parent; cur != nullptr; cur = cur->parent){
        // the joint must be continuous: the child's P1 sits on cur's P2 (p0 is placed
        // exactly on the parent's p2 in StartDrawing, so an exact comparison apart from
        // float drift). A break here = no valid start further up.
        if(QLineF(child->my_line.p1(), cur->my_line.p2()).length() > 0.5f)
            break;
        bool eligible = (cur->ik_role == StickData::IK_NONE) || (cur == provisional_start);
        if(eligible && !cur->children.isEmpty()
                && QLineF(cur->my_line.p1(), anchor_p1).length() <= radius)
            return cur; // first ancestor anchored at the start point: the root of the clicked limb
        child = cur;
    }
    return nullptr;
}

/**
 * @brief The second click's validity test: the nearest stick that can be the chain's target.
 * @details Eligibility is a whole-segment hit (like FigureAtPoint()) on a stick with no IK role
 * for which ResolveIkStartForTarget() finds a start. Among several, the one whose P2 is closest
 * wins, because in a stepchild chain the links touch and the segment test alone always picked
 * the last one.
 */
StickData *MyView::FindIkTargetCandidate(StickFigure *figure, StickData *provisional_start, const QPointF &scene_pos)
{
    if(figure == nullptr || provisional_start == nullptr) return nullptr;
    const QPointF anchor = provisional_start->my_line.p1();
    float radius = PolyPickRadius();
    StickData *best = nullptr;
    float best_dist = 0;
    for(StickData *s : figure->stick_list){
        if(s == provisional_start || s->ik_role != StickData::IK_NONE)
            continue;
        // there must be a valid start anchored at the first click and reachable from s with
        // a continuous spine: if several limbs share the anchor, it is the target's BRANCH
        // that picks the right start, not the first click's arbitrary tie-break (Group D
        // follow-up: "the target couldn't be selected with a branch between start and end")
        if(ResolveIkStartForTarget(s, anchor, provisional_start) == nullptr)
            continue;
        // eligibility: near the SEGMENT (so a click mid-stick works), like FigureAtPoint()
        QPointF a = s->my_line.p1(), b = s->my_line.p2();
        QPointF ab = b - a;
        float len2 = ab.x()*ab.x() + ab.y()*ab.y();
        float u = (len2 < 1e-9f) ? 0.0f
                : qBound(0.0f, float(((scene_pos.x()-a.x())*ab.x() + (scene_pos.y()-a.y())*ab.y()) / len2), 1.0f);
        float seg_dist = QLineF(scene_pos, a + u*ab).length();
        if(seg_dist > qMax(radius, float(s->pen.widthF()/2.0)))
            continue;
        // ...but the CHOICE among several candidates uses the ENDPOINT HANDLE (P2 = the effector):
        // in a stepchild chain the links touch, and with the segment test alone the choice
        // always landed on the last one (second-to-last almost impossible). The second-to-last's
        // P2 is on the joint, the last's on the tip, so the distance from P2
        // discriminates when two segments share the clicked point (adjustment 3).
        float p2_dist = QLineF(scene_pos, s->my_line.p2()).length();
        if(best == nullptr || p2_dist < best_dist){
            best = s;
            best_dist = p2_dist;
        }
    }
    return best;
}

// ------------------------------------------------ stickfigure multi-selection ----

/**
 * @details Segment-distance hit test (the same metric the pick tools use), against
 * every stick of the frame: the click is "on" a figure if it falls within the stick's
 * half pen width or the zoom-aware pick radius, whichever is larger. Returns nullptr
 * for a genuinely empty spot — the "click on the empty canvas" of the spec.
 */
StickFigure *MyView::FigureAtPoint(const QPointF &scene_pos)
{
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    float radius = PolyPickRadius();
    for(StickFigure *S : my_animation->current_frame->stick_figures){
        for(StickData *s : S->stick_list){
            QPointF a = s->my_line.p1(), b = s->my_line.p2();
            QPointF ab = b - a;
            float len2 = ab.x()*ab.x() + ab.y()*ab.y();
            float u = (len2 < 1e-9f) ? 0.0f
                    : qBound(0.0f, float(((scene_pos.x()-a.x())*ab.x() + (scene_pos.y()-a.y())*ab.y()) / len2), 1.0f);
            float dist = QLineF(scene_pos, a + u*ab).length();
            if(dist <= qMax(radius, float(s->pen.widthF()/2.0)))
                return S;
        }
    }
    return nullptr;
}

/**
 * @details Single place every selection change funnels through: highlights the
 * selected figures, keeps the layer-list rows in sync (guarded against signal
 * feedback), and creates/moves/destroys the transform handle — the thin light-blue
 * circle at the transform pivot (the masters' mean origin, SelectionPivotDefault(), or
 * where the user moved multi_pivot) every transformation pivots on.
 */
void MyView::UpdateMultiSelectionUI(bool recenter_pivot)
{
    if(!MultiSelectionActive()){
        ClearMultiSelection();
        return;
    }
    if(recenter_pivot)
        multi_pivot = SelectionPivotDefault(); // the selection changed: pivot at the master origins (spec)
    for(StickFigure *S : my_animation->current_frame->stick_figures)
        S->Highlight(multi_selection.contains(S));
    // layer list rows aligned with the selection (without re-entering from signals)
    multi_widget_sync = true;
    my_stick_figure_widget_list->clearSelection();
    for(StickFigure *S : multi_selection){
        if(S->linked_item)
            S->linked_item->setSelected(true);
    }
    multi_widget_sync = false;
    UpdateSelectionDecorations(); // handle + bounding box (pivot already set above)
}

/**
 * @details The figures the handle/pivot/bbox act on. A multi-selection (2+) uses its own
 * list; below that the single current figure stands in, so the same handle/space/ctrl
 * machinery covers one selected figure too (spec). Empty frame or a stickless figure →
 * no selection.
 */
QList<StickFigure*> MyView::SelectedFigures() const
{
    if(MultiSelectionActive())
        return multi_selection;
    QList<StickFigure*> out;
    if(my_animation->current_frame != nullptr){
        StickFigure *current = my_animation->CurrentFrame()->CurrentStickFigure();
        if(current != nullptr && !current->stick_list.isEmpty())
            out.append(current);
    }
    return out;
}

/**
 * @details Only the pick/transform tools carry a visible selection handle and bounding
 * box; the drawing and scene-wide tools hide them (there is nothing to pivot on).
 */
bool MyView::ToolUsesSelection() const
{
    switch(tool){
        case NOTOOL: case CLAMP: case ROTATE: case SCALE:
        case MANIPULATE: case ELONGATE:
            return true;
        default:
            return false;
    }
}

/**
 * @details The pivot the handle defaults to: the master stick's origin for a single
 * figure, the mean of the masters' origins for several (spec) — not the endpoint
 * centroid MultiSelectionCenter() computes.
 */
QPointF MyView::SelectionPivotDefault() const
{
    QPointF sum(0, 0);
    int count = 0;
    for(StickFigure *S : SelectedFigures()){
        if(S->master_stick){
            sum += S->master_stick->my_line.p1();
            count++;
        }
    }
    return count > 0 ? sum / count : QPointF(0, 0);
}

/**
 * @brief The pivot the transform tools actually rotate/scale about.
 * @details A single figure uses its persistent handle (master origin + pivot_offset), a
 * multi-selection the group pivot multi_pivot. Not the bare master origin: the user can drag the
 * handle elsewhere (see SelectionPivotDefault() for where it starts).
 */
QPointF MyView::SelectionPivotCurrent() const
{
    if(!MultiSelectionActive()){
        QList<StickFigure*> sel = SelectedFigures();
        StickFigure *S = sel.isEmpty() ? nullptr : sel.first();
        if(S != nullptr && S->master_stick != nullptr)
            return S->master_stick->my_line.p1() + S->pivot_offset;
    }
    return multi_pivot;
}

/**
 * @details Endpoint bounding box of the selection — the union of every selected stick's
 * P1/P2. ponytail: endpoints only (ignores pen width / shape overflow), matching the
 * endpoint model the rubber band and centroid already use; tighten if shapes visibly spill.
 */
QRectF MyView::SelectionBoundingBox() const
{
    QRectF box;
    for(StickFigure *S : SelectedFigures())
        for(StickData *s : S->stick_list)
            box = box.united(QRectF(s->my_line.p1(), s->my_line.p2()).normalized());
    return box;
}

/**
 * @details Single place the handle (thin light-blue circle on the pivot) and the
 * selection bounding box (thin light-blue no-fill rectangle) are (re)drawn. Removes both
 * when nothing is selected or the active tool doesn't use a selection.
 */
void MyView::UpdateSelectionDecorations(bool recenter_pivot)
{
    if(!ToolUsesSelection() || !HasActiveSelection()){
        RemoveSelectionDecorations();
        return;
    }
    if(!MultiSelectionActive()){
        // single figure: the pivot is persistent, anchored to the master with its offset — it follows
        // the master when it is dragged and is NOT reset on selection/tool change (bug 2);
        // only a Ctrl-drag repositions it (updating pivot_offset)
        QList<StickFigure*> sel = SelectedFigures();
        StickFigure *S = sel.isEmpty() ? nullptr : sel.first();
        if(S != nullptr && S->master_stick != nullptr)
            multi_pivot = S->master_stick->my_line.p1() + S->pivot_offset;
    }
    else if(recenter_pivot)
        multi_pivot = SelectionPivotDefault();
    float r = handle_size * 1.5f;
    if(multi_handle == nullptr){
        multi_handle = new QGraphicsEllipseItem();
        multi_handle->setPen(QPen(QColor(0x7f, 0xc4, 0xff), 1));
        multi_handle->setBrush(Qt::NoBrush);
        multi_handle->setZValue(200);
        scene()->addItem(multi_handle);
    }
    multi_handle->setRect(multi_pivot.x() - r, multi_pivot.y() - r, 2*r, 2*r);
    if(selection_bbox == nullptr){
        selection_bbox = new QGraphicsRectItem();
        selection_bbox->setPen(QPen(QColor(0x7f, 0xc4, 0xff), 0)); // cosmetic (zoom-invariant) thin edge
        selection_bbox->setBrush(Qt::NoBrush);
        selection_bbox->setZValue(198);
        scene()->addItem(selection_bbox);
    }
    selection_bbox->setRect(SelectionBoundingBox());
    // the transformation box's handles/box are a drawForeground overlay: on a selection
    // change they must be redrawn explicitly, otherwise those of the previous selection
    // stay as "ghosts" in the areas not invalidated by moving just the scene items (spec).
    UpdateOverlay();
}

/**
 * @brief Removes the pivot handle and the selection bounding box from the scene, if present.
 * @details Also repaints the viewport: the transformation-box handles live in drawForeground()
 * and would otherwise linger as ghosts over the area the removed items left uninvalidated.
 */
void MyView::RemoveSelectionDecorations()
{
    // delete alone takes an item off its scene; SceneRemover() (undo restore, load) may already
    // have, and a removeItem() then only warned
    delete multi_handle;
    multi_handle = nullptr;
    delete selection_bbox;
    selection_bbox = nullptr;
    // redraw the foreground: erases the handles/master overlay of the selection just
    // removed (see UpdateSelectionDecorations for the reason for the explicit repaint).
    if(viewport()) viewport()->update();
}

// ===== Stickfigure transformation box ================================================
// The move/scale/rotate gizmo drawn around the current stickfigure selection under the arrow
// (NOTOOL) tool. It is the figure-space twin of the draw-mode pixel selection above: same
// look (they share only the renderer, DrawTransformHandles()), but this one transforms whole
// FIGURES and reuses the ROTATE/SCALE tools' math instead of a QTransform on pixels.
//
// Geometry:    SelectionHandles() places 8 scale squares on SelectionBoundingBox() plus a
//              rotation knob above it (scene coords); HitSelectionHandle() maps a click to a
//              handle index, deliberately yielding priority to the stick handles (a click on a
//              stick endpoint manipulates that stick — moves from the master, rotates — and
//              never scales). SelectionHandlesActive() gates it to NOTOOL + a live selection.
// Interaction: grabbing a handle in mousePressEvent() starts a gesture — BeginSelectionScale()
//              /BeginSelectionRotate() snapshot the pre-gesture state (and are ALSO the press
//              bodies of the ROTATE/SCALE tools), ApplySelectionScale()/ApplySelectionRotate()
//              apply the drag each mouseMoveEvent(). Both pivot on SelectionPivotCurrent(), the
//              user-movable pivot (drag its handle, or Ctrl+drag; holding Space drags the
//              whole selection, pivot included).
// Rendering:   drawForeground() draws the box via DrawTransformHandles(draw_outline=false — the
//              outline is the selection_bbox scene item) and redraws every stick handle on top;
//              UpdateSelectionDecorations()/RemoveSelectionDecorations() keep the scene items in
//              sync and force the overlay repaint on any selection change.
// Beneficiaries: the arrow/select toolbar tool (widget.cpp on_cursor_clicked) and, sharing the
//              Begin*/Apply* math, the ROTATE and SCALE tool buttons. The rectangle-vs-lasso
//              rubber band for PICKING figures is chosen by the Selection menu checkbox
//              (mymainwindow.cpp, MyView::stickfig_lasso) — separate from draw-mode's lasso.

/// @details The nine handles of a transformation box around @p r: 0-3 the corners clockwise from
/// the top left, 4-7 the side midpoints from the top, 8 the rotation knob @p gap above the top
/// side. Shared by the stickfigure box and the vector Transform tool's box.
static void BoxHandles(const QRectF &r, double gap, QPointF out[9])
{
    out[0] = r.topLeft();  out[1] = r.topRight();  out[2] = r.bottomRight();  out[3] = r.bottomLeft();
    out[4] = (r.topLeft()+r.topRight())/2.0;     out[5] = (r.topRight()+r.bottomRight())/2.0;
    out[6] = (r.bottomRight()+r.bottomLeft())/2.0; out[7] = (r.bottomLeft()+r.topLeft())/2.0;
    out[8] = QPointF(r.center().x(), r.top() - gap);
}

/**
 * @details Transformation-box handles (style of the pixel-selection gizmo, applied
 * to the figure selection): 8 small squares on the axis-aligned bounding box + a rotation
 * knob above the top side. The knob sits at a screen-constant distance
 * (PolyPickRadius) so it stays the same size at every zoom.
 */
void MyView::SelectionHandles(QPointF out[9]) const
{
    BoxHandles(SelectionBoundingBox(), const_cast<MyView*>(this)->PolyPickRadius() * 3.0, out);
}

/// @details Which transformation-box handle a scene click grabs: 8 the rotation knob (checked
/// first, it sits above the box), 0-7 a scale handle, -1 none. Enforces the priority rules:
/// a click on/near any stick handle of the selection returns -1 so the click falls through to
/// normal stick manipulation (move from the master, rotate) instead of scaling. Used by
/// mousePressEvent (NOTOOL) to start a box gesture.
int MyView::HitSelectionHandle(const QPointF &scene) const
{
    if(!HasActiveSelection())
        return -1;
    QPointF h[9];
    SelectionHandles(h);
    float radius = const_cast<MyView*>(this)->PolyPickRadius();
    // the rotation knob (8) has precedence: it sits above the box and never coincides with
    // a stick handle, so it is checked first
    if(QLineF(scene, h[8]).length() <= radius)
        return 8;
    // priority to the sticks' handles (spec): if the click falls on (or near) an
    // endpoint — handle — of a stick of the selection, do NOT grab a scale handle.
    // Let the click through to the normal stick manipulation (translate from the master,
    // rotate, etc.). It applies to EVERY handle, not just the master. The box's corners coincide
    // with the outer endpoints, so the handle wins there; the side handles still scale (the
    // knob, 8, rotates and was already checked above).
    // "near" = the handle's own radius or the snap radius, whichever is larger.
    float handle_r = qMax(radius, float(handle_size) / 2.0f);
    for(StickFigure *S : SelectedFigures())
        for(StickData *s : S->stick_list){
            if(QLineF(scene, s->my_line.p1()).length() <= handle_r) return -1;
            if(QLineF(scene, s->my_line.p2()).length() <= handle_r) return -1;
        }
    for(int i = 0; i < 8; i++)
        if(QLineF(scene, h[i]).length() <= radius)
            return i;
    return -1;
}

/// @details The single drawer of the transformation gizmo, shared between the pixel selection
/// and the figures' transformation box (see drawForeground). Cosmetic light-blue style +
/// white small squares + knob: identical for both; the only variation is draw_outline
/// (the pixel box turns with the gizmo and traces its own outline here; the figure box takes it
/// from the selection_bbox scene item).
void MyView::DrawTransformHandles(QPainter *painter, const QPointF pts[9], bool draw_outline)
{
    QPen box(QColor(0, 120, 255), 1); box.setCosmetic(true); // light blue, constant thickness at every zoom
    painter->setPen(box); painter->setBrush(Qt::NoBrush);
    if(draw_outline){
        QPolygonF frame; frame << pts[0] << pts[1] << pts[2] << pts[3];
        painter->drawPolygon(frame);
    }
    painter->drawLine(pts[4], pts[8]);          // stem of the rotation knob
    double hz = PolyPickRadius() * 0.6;         // half the handle size (screen-constant)
    painter->setBrush(Qt::white);
    for(int i = 0; i < 8; i++)
        painter->drawRect(QRectF(pts[i].x()-hz, pts[i].y()-hz, 2*hz, 2*hz));
    painter->drawEllipse(pts[8], hz, hz);       // rotation knob
}

/// @details `CurrentStick()` is safe on a frame with no current figure (it returns a null
/// placeholder), so only the frame itself has to be checked here.
StickData *MyView::TextureArrowStick() const
{
    if(my_animation == nullptr || my_animation->current_frame == nullptr)
        return nullptr;
    return const_cast<MyView*>(this)->my_animation->CurrentFrame()->CurrentStick();
}

/**
 * @brief The current stick's fill or stroke brush, or an empty brush when there is none.
 * @details One accessor for the arrow's geometry, its hit test and its drag, so each asks for
 * "whichever brush this control acts on" the same way.
 */
QBrush MyView::CurrentTextureBrush(bool for_fill) const
{
    StickData *stick = TextureArrowStick();
    if(stick == nullptr)
        return QBrush(Qt::NoBrush);
    const StickData::PaintRef paint = ArrowPaint(stick);
    if(for_fill)
        return *paint.brush;
    return paint.pen->style() == Qt::NoPen ? QBrush(Qt::NoBrush) : paint.pen->brush();
}

StickData::PaintRef MyView::ArrowPaint(StickData *stick) const
{
    return stick->Paint(my_animation->CurrentVectorShape(stick));
}

/// @details What one unit of the brush's own placement measures on the canvas — the conversion
/// that lets one arrow drive both brush kinds. For a TEXTURE it is the tile's longer side, so the
/// arrow's length reads directly as "one tile is this big" and a scale of 1 draws an arrow exactly
/// one tile long. For a GRADIENT, whose coordinates are 0..1 of the box it is anchored to, it is
/// the size of that box: the shape (approximated by the stick's own length) when the gradient
/// follows the stick, the CANVAS when it doesn't — because an unanchored gradient really does span
/// the scene rect (see SceneAnchoredGradient()), and measuring it against the stick instead would
/// make the arrow wildly oversensitive, moving the fill a whole canvas per stick-length dragged.
qreal MyView::ArrowUnit(const QBrush &brush) const
{
    if(brush.style() == Qt::TexturePattern && !brush.textureImage().isNull())
        return qMax(1, qMax(brush.textureImage().width(), brush.textureImage().height()));
    StickData *stick = TextureArrowStick();
    if(stick != nullptr && !*ArrowPaint(stick).brush_follows_stick && scene() != nullptr){
        const QRectF box = scene()->sceneRect();
        return qMax(1.0, qMin(box.width(), box.height()));
    }
    const int shape = my_animation->CurrentVectorShape(stick);
    if(shape >= 0){ // drawn freely around the stick, whose length says nothing about its size
        const QRectF box = VectorPath(stick->vector_shapes[shape], stick->PolygonTransform()).boundingRect();
        return qMax(40.0, qMax(box.width(), box.height()));
    }
    return qMax(40.0, stick == nullptr ? 0.0 : stick->my_line.length());
}

/// @details How far the brush's own placement frame is turned from the scene's, which everything
/// stored in that frame has to be rotated by to be talked about in scene terms. Zero unless the
/// paint is anchored to the stick — StickGraphicsItem::BrushFrameAngle() is the single source of
/// truth, shared with the paint path so the arrow cannot point somewhere the fill isn't.
qreal MyView::ArrowFrameAngle() const
{
    StickData *stick = TextureArrowStick();
    return stick == nullptr ? 0.0
         : StickGraphicsItem::BrushFrameAngle(stick, *ArrowPaint(stick).brush_follows_stick);
}

/// @details Reads whichever placement this brush kind keeps and converts it to scene units AND
/// scene axes, so everything downstream — the drawing, the hit test, the drag — is written once
/// instead of twice.
///
/// The axes are the half that was missing: a stick-anchored placement is stored in the stick's own
/// frame (a texture's offset is a translation the local frame then rotates, an ObjectMode
/// gradient's is a displacement inside a box ObjectGradientTurn() turns), so reading it as if it
/// were scene coordinates made a drag move the paint off along the stick's angle instead of along
/// the drag — backwards for a stick pointing the other way.
MyView::ArrowXf MyView::ReadArrow(const QBrush &brush) const
{
    const qreal unit = ArrowUnit(brush);
    const bool is_gradient = (brush.gradient() != nullptr);
    const TextureXf xf = is_gradient ? ReadGradientXf(brush) : ReadTextureXf(brush);
    const qreal turn = ArrowFrameAngle();
    ArrowXf out;
    out.angle = xf.angle + turn;
    // a gradient keeps BOTH in fractions of the box; a texture keeps the offset already in length
    // units (of its frame), and as scale a factor on the tile's pixels
    out.offset = QTransform().rotate(turn).map(is_gradient ? xf.offset * unit : xf.offset);
    out.length = xf.scale * unit;
    return out;
}

/// @details The exact inverse of ReadArrow(), so a drag that lands the arrow where the user let go
/// reads back as the arrow they see.
void MyView::WriteArrow(QBrush *brush, const ArrowXf &arrow) const
{
    const qreal unit = ArrowUnit(*brush);
    const bool is_gradient = (brush->gradient() != nullptr);
    const qreal turn = ArrowFrameAngle();
    const QPointF offset = QTransform().rotate(-turn).map(arrow.offset);
    TextureXf xf;
    xf.angle = arrow.angle - turn;
    xf.scale = qMax(1e-3, arrow.length / unit);
    xf.offset = is_gradient ? offset / unit : offset;
    if(is_gradient)
        WriteGradientXf(brush, xf);
    else
        WriteTextureXf(brush, xf);
}

/// @details Anchored beside the stick (TextureArrowAnchor()) rather than on the scene origin:
/// the arrow has to stay next to the stick it belongs to at any zoom or position, and the offset
/// it shows is meaningful relative to the stick anyway. Everything else is the polar form of the
/// texture's own transform — see TextureXf.
bool MyView::TextureArrowPoints(bool for_fill, QPointF *tail, QPointF *tip) const
{
    if(for_fill ? !show_fill_texture_arrow : !show_stroke_texture_arrow)
        return false;
    StickData *stick = TextureArrowStick();
    if(stick == nullptr || stick->view == nullptr)
        return false;
    // a type that doesn't pass the brush to the painter has no fill (or stroke) to
    // aim at, however much geometry the brush holds: the arrow would be a handle on
    // something that isn't visible. Same predicates UpdateSliders() uses to turn off the selectors
    if(for_fill ? !stick->PaintsFill() : !stick->PaintsStroke())
        return false;
    // a vector stick paints its SHAPES: with no current one there is nothing to aim at
    if(stick->stick_type == StickData::VECTOR && my_animation->CurrentVectorShape(stick) < 0)
        return false;
    const QBrush brush = CurrentTextureBrush(for_fill);
    // a solid colour and an empty brush have no geometry to show, as for AlignBrush().
    // Texture and gradient do, each its own: ReadArrow() brings both into scene units
    const bool has_tile = (brush.style() == Qt::TexturePattern && !brush.textureImage().isNull());
    if(!has_tile && brush.gradient() == nullptr)
        return false;
    const ArrowXf arrow = ReadArrow(brush);
    *tail = ArrowBase(for_fill, arrow.angle) + arrow.offset;
    *tip = *tail + QLineF::fromPolar(arrow.length, -arrow.angle).p2();
    return true;
}

/// @details The stand-off is what makes the arrow reachable at all, and it has to be measured in
/// GRAB radii rather than in scene units: everything it must not collide with — the stick's own
/// endpoint handles and the transformation box's — is picked within PolyPickRadius() or half a
/// handle, so clearing the larger of those twice over is clear by construction at any zoom and
/// for any stick length. Pushing it out along the stick's NORMAL is what clears the box's side
/// mid-handles, which for a single straight stick (whose bounding box is a degenerate line) sit
/// exactly on the stick itself.
///
/// The SIDE is chosen by where the arrow points, so that the arrow leads away from the stick
/// rather than back across it. Without that the whole stand-off is defeatable by one particular
/// arrow length — the one that lands the tip back on the stick — and since the length is the
/// texture's scale, that length is a value the user can perfectly well be sitting on.
QPointF MyView::TextureArrowAnchor(const StickData *stick, qreal angle) const
{
    const QPointF middle = stick->my_line.pointAt(0.5);
    QLineF axis = stick->my_line;
    if(axis.length() < 1e-6)
        axis = QLineF(middle, middle + QPointF(1, 0)); // zero-length stick: arbitrary normal
    QPointF normal(-axis.dy() / axis.length(), axis.dx() / axis.length());
    const QPointF direction = QLineF::fromPolar(1.0, -angle).p2();
    if(QPointF::dotProduct(normal, direction) < 0)
        normal = -normal;
    const qreal stand_off = qMax(const_cast<MyView*>(this)->PolyPickRadius() * 2.5f,
                                 handle_size * 1.5f);
    return middle + normal * stand_off;
}

/// @details The one case where the offset is not small: a single tile pinned to the canvas is where
/// its offset says, in canvas coordinates. Added to the stick's position that would put the arrow
/// far from both, so the stick's own origin is taken out and the arrow stands by the tile.
QPointF MyView::ArrowBase(bool for_fill, qreal angle) const
{
    StickData *stick = TextureArrowStick();
    const StickData::PaintRef paint = ArrowPaint(stick);
    const QPointF anchor = TextureArrowAnchor(stick, angle);
    if(for_fill && paint.brush->style() == Qt::TexturePattern
            && !*paint.texture_tiled && !*paint.brush_follows_stick)
        return anchor - stick->ShapeFrame().map(QPointF(0, 0));
    return anchor;
}

/// @details is_pressed is what lets mouseMoveEvent() run the drag: a vector tool's press clears it.
bool MyView::TextureArrowPress(const QPointF &scene)
{
    bool on_tip = true;
    if(!HitTextureArrow(scene, &texture_arrow_is_fill, &on_tip))
        return false;
    StoreUndo(); // one undo step for the whole drag
    texture_arrow_gesture = on_tip ? 2 : 1;
    QPointF tip;
    TextureArrowPoints(texture_arrow_is_fill, &texture_arrow_tail, &tip);
    is_pressed = true;
    return true;
}

/// @details The priority rules of the spec, in the order they are checked: a transformation-box
/// handle wins, then any stick endpoint handle of the selection, then the arrows. The stick-
/// handle guard is the same test (and the same radius) HitSelectionHandle() uses for the mirror
/// rule one level up, so the three pickable things agree on what "on a handle" means.
bool MyView::HitTextureArrow(const QPointF &scene, bool *for_fill, bool *on_tip) const
{
    if(SelectionHandlesActive() && HitSelectionHandle(scene) >= 0)
        return false;
    const float radius = const_cast<MyView*>(this)->PolyPickRadius();
    const float handle_r = qMax(radius, float(handle_size) / 2.0f);
    for(StickFigure *S : SelectedFigures())
        for(StickData *s : S->stick_list){
            if(QLineF(scene, s->my_line.p1()).length() <= handle_r) return false;
            if(QLineF(scene, s->my_line.p2()).length() <= handle_r) return false;
        }
    // the tip before the tail, and the fill before the stroke: two arrows with the same
    // transform overlap exactly, and without a fixed order which of the two gets
    // grabbed would be down to chance
    for(int pass = 0; pass < 2; pass++)
        for(bool fill : { true, false }){
            QPointF tail, tip;
            if(!TextureArrowPoints(fill, &tail, &tip))
                continue;
            if(QLineF(scene, pass == 0 ? tip : tail).length() <= radius * 1.2f){
                *for_fill = fill;
                *on_tip = (pass == 0);
                return true;
            }
        }
    return false;
}

/// @details Writes straight onto the live StickData, like every other drag in this view: the
/// undo snapshot for the whole gesture was pushed once at press.
void MyView::DragTextureArrow(const QPointF &scene)
{
    StickData *stick = TextureArrowStick();
    if(stick == nullptr)
        return;
    const bool for_fill = texture_arrow_is_fill;
    QBrush brush = CurrentTextureBrush(for_fill);
    if(brush.style() != Qt::TexturePattern && brush.gradient() == nullptr)
        return;
    ArrowXf arrow = ReadArrow(brush);
    if(texture_arrow_gesture == 1){
        arrow.offset = scene - ArrowBase(for_fill, arrow.angle);
    }
    else{
        const QLineF shaft(texture_arrow_tail, scene); // tail locked at press: see the field
        arrow.angle = -shaft.angle();       // QLineF counts counter-clockwise, QTransform clockwise
        arrow.length = qMax(1.0, shaft.length());
    }
    WriteArrow(&brush, arrow);
    const StickData::PaintRef paint = ArrowPaint(stick);
    if(for_fill)
        *paint.brush = brush;
    else
        paint.pen->setBrush(brush);
    if(stick->view)
        stick->view->Refresh(0);
    if(viewport()) UpdateOverlay(); // the arrow itself is drawn in the foreground
}

// ===== DISPLACE tool ==================================================================
// Selects like the arrow tool (the shared NOTOOL branch of mousePressEvent()), but a drag never
// rotates the skeleton: it moves the current stick's DRAWN shape, and the knob turns it about its
// own centre. Both edit the Stick Transform (StickData::MoveDrawnShape()/TurnDrawnShape()), so the
// tab's sliders follow, and the skeleton, its handles and the children (for the local set) stay.

/// @details The knob goes along the drawn stick's own direction, so it turns with the shape and
/// shows its current angle; PolyPickRadius() keeps its distance the same on screen at any zoom.
/// TextureArrowStick() is simply the null-safe current stick.
bool MyView::DisplaceHandles(QPointF *centre, QPointF *knob) const
{
    if(tool != DISPLACE || draw_mode)
        return false;
    StickData *stick = TextureArrowStick();
    if(stick == nullptr || stick->view == nullptr)
        return false;
    const qreal len = stick->my_line.length();
    *centre = stick->DrawnCentre();
    QPointF axis = stick->ShapeFrame().map(stick->ShapeCentre(len) + QPointF(0, 1)) - *centre;
    const qreal axis_len = QLineF(QPointF(0, 0), axis).length();
    axis = axis_len > 1e-9 ? axis / axis_len : QPointF(0, -1);
    *knob = *centre + axis * (const_cast<MyView*>(this)->PolyPickRadius() * 4.0);
    return true;
}

/**
 * @brief Which DISPLACE handle a scene point grabs.
 * @return 1 on the centre handle, 2 on the knob, 0 elsewhere or when there are no handles.
 * @details The knob is tested first: it can sit over the centre handle for a very short stick,
 * and turning is the gesture that would otherwise become unreachable.
 */
int MyView::HitDisplaceHandle(const QPointF &scene) const
{
    QPointF centre, knob;
    if(!DisplaceHandles(&centre, &knob))
        return 0;
    const float radius = const_cast<MyView*>(this)->PolyPickRadius() * 1.2f;
    if(QLineF(scene, knob).length() <= radius)
        return 2;
    if(QLineF(scene, centre).length() <= radius)
        return 1;
    return 0;
}

/**
 * @brief Latches the press for a move (1) or turn (2) of the current stick's drawn shape.
 * @details Copies the edited transform set (global_xf or local_xf per displace_global) and the
 * drawn centre, which DragDisplace() re-applies the whole drag to. The undo snapshot is deferred
 * to the first real move.
 */
void MyView::BeginDisplace(int gesture)
{
    StickData *stick = TextureArrowStick();
    if(stick == nullptr)
        return;
    displace_gesture = gesture;
    displace_undo_taken = false;
    displace_xf0 = displace_global ? stick->global_xf : stick->local_xf;
    displace_press = coord;
    displace_centre = stick->DrawnCentre();
}

/**
 * @details Restores the set latched at press and applies the WHOLE drag to it each time, rather than
 * the step since the last event, so rounding cannot accumulate and the shape stays glued to the
 * cursor. Nothing happens inside Qt's drag distance, which is also where the deferred StoreUndo()
 * waits: a click that only selects leaves no empty undo step.
 */
void MyView::DragDisplace(const QPointF &scene)
{
    StickData *stick = TextureArrowStick();
    if(stick == nullptr || stick->frozen)
        return; // frozen: never displaced (before the deferred StoreUndo(), so no empty step)
    if(!displace_undo_taken){
        if((mapFromScene(scene) - mapFromScene(displace_press)).manhattanLength()
                < QApplication::startDragDistance())
            return;
        StoreUndo();
        displace_undo_taken = true;
    }
    (displace_global ? stick->global_xf : stick->local_xf) = displace_xf0;
    if(displace_gesture == 1){
        stick->MoveDrawnShape(scene - displace_press, displace_global);
    }
    else{
        // y points down, so atan2 grows clockwise on screen, which is QTransform::rotate()'s sense
        const QPointF from = displace_press - displace_centre, to = scene - displace_centre;
        const qreal turned = (atan2(to.y(), to.x()) - atan2(from.y(), from.x())) * 180.0 / M_PI;
        stick->TurnDrawnShape(std::remainder(turned, 360.0), displace_global);
    }
    if(stick->view)
        stick->view->Refresh(1);
    if(displace_global)
        for(StickData *s : stick->children)
            if(s->view)
                s->view->Refresh(1);
    if(refresh_transform_panel)
        refresh_transform_panel(stick);
    if(viewport()) UpdateOverlay(); // the handles are drawn in the foreground
}

/// @details The transformation box is active/grabbable only with the select tool (NOTOOL) and a
/// selection present: the other tools (the dedicated ROTATE/SCALE, drawing, DISPLACE) show none.
bool MyView::SelectionHandlesActive() const
{
    return tool == NOTOOL && HasActiveSelection();
}

/// @details Pre-gesture snapshot + buffers for the rotation, identical to those the ROTATE
/// tool used to prepare inline: pivot = SelectionPivotCurrent() (movable handle), initial
/// angle of each stick in angle_buffer2, master origin in origin_pos_buffer.
void MyView::BeginSelectionRotate()
{
    StoreUndo();
    StickFigure::start_stick_figure_rotation = true;
    multi_center_buffer = SelectionPivotCurrent();
    multi_pivot = multi_center_buffer;
    for(StickFigure *S : SelectedFigures()){
        if(S->master_stick && S->stick_list.count() > 0){
            S->origin_pos_buffer = S->master_stick->my_line.p1();
            for(StickData *s : S->stick_list){
                if(s->view) s->view->angle_buffer2 = s->my_line.angle();
            }
        }
    }
}

/// @details Like BeginSelectionRotate() but for scaling: stores the length/thickness of
/// each stick (scale_buffer/width_buffer) and the master's origin. The figures' scale is
/// UNIFORM (StickGraphicsItem::Scale takes a single factor), so the edge handles
/// also scale uniformly like the corner ones (ponytail: non-uniform is out of scope,
/// the figure scale model doesn't support it).
void MyView::BeginSelectionScale()
{
    StoreUndo();
    StickFigure::start_stick_figure_scale = true;
    multi_center_buffer = SelectionPivotCurrent();
    multi_pivot = multi_center_buffer;
    for(StickFigure *S : SelectedFigures()){
        if(S->master_stick && S->stick_list.count() > 0){
            S->origin_pos_buffer = S->master_stick->my_line.p1();
            for(StickData *s : S->stick_list){
                if(s->view){
                    s->view->scale_buffer = s->my_line.length();
                    s->view->width_buffer = s->pen.width();
                }
            }
        }
    }
}

/// @details Rotation body, extracted from the ROTATE case of mouseMove: single figure and
/// multi rotate about the handle (multi_center_buffer). Incremental (starting_coord
/// reset on every call); each stick rotates, then the master orbits the fixed pivot.
void MyView::ApplySelectionRotate()
{
    if(!HasActiveSelection())
        return;
    QPointF center = multi_center_buffer;
    float angle = QLineF(coord, center).angle() - QLineF(starting_coord, center).angle();
    if(angle > 180) angle -= 360;
    else if(angle < -180) angle += 360;
    starting_coord = coord;
    bool single = !MultiSelectionActive();
    for(StickFigure *S : SelectedFigures()){
        if(S->stick_list.count() > 0 && S->master_stick){
            QLineF connect_center(center, S->master_stick->my_line.p1());
            connect_center.setAngle(connect_center.angle() + angle);
            for(StickData *s : S->stick_list){
                if(s->view){
                    s->view->Rotate(angle);
                    s->view->angle_buffer2 += angle;
                }
            }
            QLineF delta(S->origin_pos_buffer, connect_center.p2());
            S->Traslate(delta.dx(), delta.dy());
            S->origin_pos_buffer = S->master_stick->my_line.p1();
            if(single)
                S->pivot_offset = center - S->master_stick->my_line.p1();
        }
    }
    if(single) UpdateSelectionDecorations(false);
    else       UpdateMultiSelectionUI();
    if(viewport()) UpdateOverlay(); // redraws the box handles that follow the selection
}

/// @details Scale body, extracted from the SCALE case of mouseMove: absolute factor
/// dist(coord)/dist(press) about the handle (multi_center_buffer). Uniform.
void MyView::ApplySelectionScale()
{
    if(!HasActiveSelection())
        return;
    QPointF center = multi_center_buffer;
    float start_dist = QLineF(starting_coord, center).length();
    if(start_dist < 1)
        return; // press exactly on the pivot: division by (almost) zero
    float scale_amount = QLineF(coord, center).length() / start_dist;
    bool single = !MultiSelectionActive();
    for(StickFigure *S : SelectedFigures()){
        if(S->stick_list.count() > 0 && S->master_stick){
            QLineF actual_dist_from_center(S->master_stick->my_line.p1(), center);
            QLineF original_dist_from_center(S->origin_pos_buffer, center);
            float dx = -original_dist_from_center.dx()*scale_amount + actual_dist_from_center.dx();
            float dy = -original_dist_from_center.dy()*scale_amount + actual_dist_from_center.dy();
            S->Traslate(dx, dy);
            for(StickData *s : S->stick_list){
                if(s->view) s->view->Scale(scale_amount);
            }
            if(single)
                S->pivot_offset = center - S->master_stick->my_line.p1();
        }
    }
    if(single) UpdateSelectionDecorations(false);
    else       UpdateMultiSelectionUI();
    if(viewport()) UpdateOverlay();
}

/**
 * @brief Replaces the multi-selection wholesale and refreshes highlight, handle and layer rows.
 * @details The entry point for the rubber band and the layer list. The first figure becomes the
 * current one; fewer than two figures makes UpdateMultiSelectionUI() clear everything.
 */
void MyView::SetMultiSelectionList(const QList<StickFigure*> &figures)
{
    multi_selection = figures;
    if(multi_selection.count() > 1 && my_animation->current_frame->stick_figures.contains(multi_selection.first()))
        my_animation->UpdateSelection(multi_selection.first());
    UpdateMultiSelectionUI(true);
}

/**
 * @details Shift+click: the first addition seeds the set with the current figure, so
 * "current + clicked" become the initial pair.
 */
void MyView::AddToMultiSelection(StickFigure *figure)
{
    if(figure == nullptr)
        return;
    if(multi_selection.isEmpty() && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
            && my_animation->CurrentFrame()->CurrentStickFigure() != figure)
        multi_selection.append(my_animation->CurrentFrame()->CurrentStickFigure());
    if(!multi_selection.contains(figure))
        multi_selection.append(figure);
    UpdateMultiSelectionUI(true);
}

/**
 * @brief Removes one figure from the multi-selection (Alt+click).
 * @details Dropping below two figures clears the multi-selection UI, so the single-selection
 * handle and bounding box are redrawn right after for the figure that is left.
 */
void MyView::RemoveFromMultiSelection(StickFigure *figure)
{
    multi_selection.removeAll(figure);
    UpdateMultiSelectionUI(true); // below 2 selected the UI clears everything by itself
    // down to a single figure: show the single selection's handle/bounding box
    UpdateSelectionDecorations(true);
}

/**
 * @details Called each mouseMove during a band drag. Two figures or more become a
 * multi-selection (transform box + pivot). Exactly one becomes a plain single selection
 * (that figure is promoted to CurrentStickFigure, highlighted, its layer row selected, its
 * handle/bounding box shown) — this is the case the old inline code missed: it stored a
 * one-element multi_selection, which MultiSelectionActive() (count > 1) rejects, so the
 * else branch re-highlighted the OLD current figure and the release path then wiped the
 * one-element list — the band appeared to do nothing. Zero enclosed clears the selection
 * (CurrentStickFigure = nullptr; CurrentStick() stays null-safe, see frame.h).
 */
void MyView::ApplyBandSelection(const QList<StickFigure*> &touched)
{
    Frame *frame = my_animation->current_frame;
    if(frame == nullptr)
        return;
    if(touched.count() >= 2){
        multi_selection = touched;
        UpdateMultiSelectionUI(true); // box + pivot at the masters' mean origin (SelectionPivotDefault())
        return;
    }
    // 0 or 1 figure: no multi-selection; the single selection (CurrentStickFigure)
    // becomes the enclosed figure, or none if the band encloses none
    multi_selection.clear();
    StickFigure *pick = touched.isEmpty() ? nullptr : touched.first();
    for(StickFigure *S : frame->stick_figures)
        S->Highlight(S == pick);
    frame->CurrentStickFigure() = pick;
    // realign the layer list to the single selection without re-entering from its signals
    multi_widget_sync = true;
    my_stick_figure_widget_list->clearSelection();
    // no figure = no CURRENT row, not just no selected row: the list selects
    // through currentItemChanged, which doesn't fire when re-clicking the row that is already
    // current — the figure just deselected thus stayed unselectable from the list
    if(pick == nullptr)
        my_stick_figure_widget_list->setCurrentItem(nullptr);
    if(pick != nullptr){
        if(!pick->stick_list.isEmpty())
            frame->SelectStick(pick);
        if(pick->linked_item){
            pick->linked_item->setSelected(true);
            my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(pick->linked_item));
        }
    }
    multi_widget_sync = false;
    RemoveSelectionDecorations();      // away with any box/pivot of a previous multi-selection
    if(pick != nullptr)
        UpdateSelectionDecorations(true); // handle + bounding box of the single selection
}

/// @details Complements SelectedFigures() within the current frame (stickless figures are
/// skipped: they cannot carry a selection) and commits the result through
/// ApplyBandSelection(), so 0, 1 or 2+ figures land in the same states a rubber band gives.
void MyView::SelectInverse()
{
    if(my_animation->current_frame == nullptr)
        return;
    QList<StickFigure*> selected = SelectedFigures();
    QList<StickFigure*> inverse;
    for(StickFigure *S : my_animation->current_frame->stick_figures){
        if(!S->stick_list.isEmpty() && !selected.contains(S))
            inverse.append(S);
    }
    ApplyBandSelection(inverse);
}

/**
 * @brief Drops the multi-selection: un-highlights, resyncs the layer list, deletes the pivot
 *        handle, the bounding box and the rubber band, and resets every selection gesture flag.
 * @details Safe at any time. Figures may already be dead after an undo or frame change, so only
 * those still in the current frame are touched.
 */
void MyView::ClearMultiSelection()
{
    bool had_selection = !multi_selection.isEmpty();
    for(StickFigure *S : multi_selection){
        // the figures may already be dead (undo/frame change): touch only the live ones
        if(my_animation->current_frame != nullptr
                && my_animation->current_frame->stick_figures.contains(S)
                && S != my_animation->CurrentFrame()->CurrentStickFigure())
            S->Highlight(false);
    }
    multi_selection.clear();
    // realign the layer list to the single selection: without this the rows stayed
    // multi-selected and the selection seemed not to have broken
    if(had_selection && my_animation->current_frame != nullptr){
        multi_widget_sync = true;
        my_stick_figure_widget_list->clearSelection();
        StickFigure *current = my_animation->CurrentFrame()->CurrentStickFigure();
        if(current != nullptr && current->linked_item){
            current->linked_item->setSelected(true);
            my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(current->linked_item));
        }
        multi_widget_sync = false;
    }
    RemoveSelectionDecorations(); // handle + bounding box
    if(selection_band != nullptr){
        scene()->removeItem(selection_band);
        delete selection_band;
        selection_band = nullptr;
    }
    band_dragging = false;
    multi_dragging = false;
    pivot_dragging = false;
    space_dragging = false;
    sel_box_gesture = 0;
    band_is_lasso = false;
    band_poly.clear();
}

/**
 * @details Mean of every selected stick's endpoints — cheap, stable while dragging,
 * and matching the intuitive "center of what I selected".
 */
QPointF MyView::MultiSelectionCenter() const
{
    QPointF sum(0, 0);
    int count = 0;
    for(StickFigure *S : multi_selection){
        for(StickData *s : S->stick_list){
            sum += s->my_line.p1() + s->my_line.p2();
            count += 2;
        }
    }
    return count > 0 ? sum / count : QPointF(0, 0);
}

/**
 * @brief The selection as row indices into current_frame->stick_figures.
 * @details For the undo machinery: figure pointers die on a snapshot restore, indices survive.
 * Paired with SetMultiSelectionByIndices().
 */
QList<int> MyView::MultiSelectionIndices() const
{
    QList<int> indices;
    if(my_animation->current_frame == nullptr)
        return indices;
    for(StickFigure *S : multi_selection){
        int idx = my_animation->current_frame->stick_figures.indexOf(S);
        if(idx >= 0)
            indices.append(idx);
    }
    return indices;
}

/**
 * @brief Rebuilds the multi-selection from indices after an undo/redo restore.
 * @details Out-of-range indices are ignored; fewer than two valid figures leaves no
 * multi-selection (it is cleared instead).
 */
void MyView::SetMultiSelectionByIndices(const QList<int> &indices)
{
    QList<StickFigure*> figures;
    for(int idx : indices){
        if(idx >= 0 && idx < my_animation->current_frame->stick_figures.count())
            figures.append(my_animation->current_frame->stick_figures[idx]);
    }
    if(figures.count() > 1)
        SetMultiSelectionList(figures);
    else
        ClearMultiSelection();
}

/**
 * @details Batch delete of the selection: one snapshot, then the single-figure
 * routine per figure (which already enforces the at-least-one-layer rule and moves
 * the current selection to a survivor).
 */
void MyView::DeleteMultiSelection()
{
    if(!MultiSelectionActive())
        return;
    StoreUndo();
    QList<StickFigure*> victims = multi_selection;
    ClearMultiSelection();
    for(StickFigure *S : victims){
        if(!my_animation->current_frame->stick_figures.contains(S))
            continue;
        if(my_animation->current_frame->stick_figures.count() <= 1)
            break; // last-layer rule: DeleteStickFigure() would refuse with a popup per figure
        my_stick_figure_widget_list->clearSelection();
        if(S->linked_item)
            S->linked_item->setSelected(true);
        DeleteStickFigure();
    }
}

//Leave the tool being used
/**
 * @details Runs when a tool is left (from SetTool()). Whatever the tool, it deselects all
 * vertices, finishes an open DRAWPOLY/DRAWMULTI vertex session, clears the vertex-drag state
 * and leaves vector mode. Per tool: on the DRAW* tools a half-drawn stick (draw_count==1) is
 * removed from the scene and StickFigure::CancelDrawing() throws it away, so switching tools
 * mid-draw never leaves a dangling stick; leaving DRAWIMG also frees image_draw_buffer;
 * leaving DRAWFREEHAND exits draw mode; leaving DRAW_IK cancels a half-made chain. The
 * other tools have no per-tool cleanup.
 */
void MyView::ChangeTool()
{
    // changing tool deselects all vertices (spec) and closes any vertex-adding
    // session, whichever tool was active
    DeselectAllVertices();
    if(poly_session_active)
        FinishPolygonSession();
    poly_drag_idx = -1;
    poly_vertex_drag = false;
    ExitVectorMode(); // switching tool leaves vector draw mode too (spec)
    switch(tool)
    {
        case(NOTOOL):
        {
            break;
        }
        case(DRAW):
        case(DRAWCIRCLE):
        case(DRAWRECT):
        case(DRAWTAPER):
        case(DRAWTRAPEZOID):
        case(DRAWIMG):
        case(DRAWTEXT):
        case(DRAWVECTOR):
        {
            my_animation->UpdateTab(tool); // updates ui panels
            if(!my_animation->current_frame->stick_figures.isEmpty()
                    && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr)
            {
                // if you were drawing a stick and switch before finishing it, delete it!
                if(my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1)
                {
                    // no manual removeItem here: since Phase 2c CurrentStick() is a StickData
                    // (NOT a QGraphicsItem — the old cast was a type-pun on an unrelated
                    // pointer, UB); CancelDrawing() already detaches the view from the scene via
                    // FramePresenter::DetachView()
                    my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
                }
            }
            if(tool == DRAWIMG){
                delete image_draw_buffer;
                image_draw_buffer = nullptr;
            }
            break;
        }
        case(MANIPULATE):
        {
            break;
        }
        case(DRAWFREEHAND):
        {
            // leaving the freehand tool: close any drawing session (spec:
            // any other tool leaves draw mode), or discard a half-clicked base
            if(draw_mode)
                ExitDrawMode();
            else if(!my_animation->current_frame->stick_figures.isEmpty()
                    && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
                    && my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1){
                my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
            }
            break;
        }
        case (DRAW_IK):
        {
            if(ik_drawing)
                CancelIkDrawing();
            break;
        }
        case(ROTATE):
        {
            break;
        }
        case(SCALE):
        {
            break;
        }
        case(ELONGATE):
        {
            break;
        }
        case(MOVESCENE):
        {
            break;
        }
        case(ROTATESCENE):
        {
            break;
        }
        case(SCALESCENE):
        {
            break;
        }
        case(JOIN):
        {
            break;
        }
        case(SPLIT):
        {
            break;
        }
        case(DRAWPOLY):
        case(DRAWMULTI):
        {
            my_animation->UpdateTab(tool); // updates ui panels
            if(!my_animation->current_frame->stick_figures.isEmpty()
                    && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr)
            {
                // half-drawn base (a single click): throw it away as for the other DRAW* tools
                if(my_animation->CurrentFrame()->CurrentStickFigure()->draw_count==1)
                {
                    my_animation->CurrentFrame()->CurrentStickFigure()->CancelDrawing();
                }
            }
            break;
        }
    }
}

/**
 * @details The wheel steps the current-stick selection up/down the frame's z-order,
 * skipping over sticks that belong to other figures (only stops on ones in the current
 * figure's stick_list). Handy for reaching an overlapped stick without clicking it.
 * Selection changes go through Frame::SelectStick(); Highlight(false) clears the old
 * emphasis first.
 */
void MyView::wheelEvent(QWheelEvent *event)
{
    if(my_animation->CurrentFrame()->CurrentStickFigure() !=nullptr){
        if(!my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty() && my_animation->CurrentFrame()->CurrentStickFigure()->current_stick!=nullptr){
            int idx = my_animation->CurrentFrame()->total_sticks.indexOf(my_animation->CurrentFrame()->CurrentStickFigure()->current_stick);
            if(event->angleDelta().y()>0){
                for(int j = idx+1;j<my_animation->CurrentFrame()->total_sticks.length();j++){
                    if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.contains(my_animation->CurrentFrame()->total_sticks[j])){
                        my_animation->CurrentFrame()->CurrentStickFigure()->Highlight(false);

                        my_animation->CurrentFrame()->SelectStick(my_animation->CurrentFrame()->CurrentStickFigure(),my_animation->CurrentFrame()->total_sticks[j]);
                        break;
                    }
                }
            }
            else{
                for(int j = idx-1;j>-1;j--){
                    if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.contains(my_animation->CurrentFrame()->total_sticks[j])){
                        my_animation->CurrentFrame()->CurrentStickFigure()->Highlight(false);
                        my_animation->CurrentFrame()->SelectStick(my_animation->CurrentFrame()->CurrentStickFigure(),my_animation->CurrentFrame()->total_sticks[j]);
                        break;
                    }
                }
            }
            my_animation->CurrentFrame()->CurrentStickFigure()->Refresh(0);
        }
    }
}



// mouse released
/**
 * @details Ends a gesture. On left release it finalizes an interactive stick rotation
 * (StickGraphicsItem::EndRotation()) and refreshes the figure icon/layer thumbnail; for
 * the scene-wide tools (MOVESCENE/ROTATESCENE/SCALESCENE) it refreshes EVERY figure's
 * icon, since those tools move the whole frame, not just the selected layer. Right/
 * middle release restores the default transform anchor used by pan/zoom.
 */
void MyView::mouseReleaseEvent(QMouseEvent *event)
{
    ResumeLayerEffects();
    // draw mode: ends the current stroke, none of the selection/tool logic below
    if(draw_mode){
        if(event->button()==Qt::LeftButton && (draw_tool==DT_SEL_RECT || draw_tool==DT_SEL_LASSO || draw_tool==DT_SEL_POLY || draw_tool==DT_TRANSFORM)){
            if(draw_sel_gesture)
                DrawSelRelease(coord);
        } else if(event->button()==Qt::LeftButton && draw_shaping){
            draw_shaping = false;
            StrokeDrawShape(QRectF(starting_coord, coord).normalized(), draw_tool == DT_ELLIPSE);
            if(viewport()) viewport()->update(); // the preview goes
        } else if(event->button()==Qt::LeftButton && draw_adjusting){
            is_pressed = false;
            draw_adjusting = ADJUST_NONE;
            draw_pressure_val = 1.0; // as at the end of a stroke
            UpdateOverlay(); // the silhouette goes
        } else if(event->button()==Qt::LeftButton && draw_stroking){
            is_pressed = false;
            draw_stroking = false;
            draw_magnet_source = QImage(); // a canvas-sized copy once the magnet has written
            draw_tone_source = QImage();
            draw_tone_mask = QImage();
            draw_pressure_val = 1.0; // reset: the next mouse stroke (no tabletEvent) stays at full pressure
            PushDrawUndo(); // every COMPLETED stroke/erase = one local undo/redo step
        }
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }
    if(VectorMouseRelease(event)){
        is_pressed = false;
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }
    if(event->button()==Qt::LeftButton){
        is_pressed = false;
        // DRAWMULTI: a handle pressed and released without dragging reopens the session, so
        // the next clicks grow a branch from that vertex (P2: the main line resumes growing)
        if(tool == DRAWMULTI && poly_drag_needs_undo && poly_drag_idx >= 0){
            StickData *line = PolySessionStick(StickData::MULTILINE);
            if(line != nullptr){
                int last = line->view->SceneVertices().length() - 1;
                poly_session_active = true;
                poly_session_extends = false;
                poly_session_resumed = true;
                poly_branch_from = poly_drag_idx >= last ? -1 : poly_drag_idx;
            }
        }
        poly_drag_needs_undo = false;
        poly_drag_idx = -1;      // end of any vertex drag (DRAWPOLY)
        poly_vertex_drag = false; // end of any Ctrl-drag of the vertex selection
        multi_dragging = false;
        pivot_dragging = false;
        sel_box_gesture = 0; // end of any drag of a transformation box handle
        texture_arrow_gesture = 0; // end of any drag of a texture arrow
        displace_gesture = 0; // end of any DISPLACE move/turn
        manipulate_keep_shape = false; // the next Alt drag latches its own shape
        if(band_dragging){
            band_dragging = false;
            // the rubber band always goes away at release (the selection stays)
            if(selection_band != nullptr){
                scene()->removeItem(selection_band);
                delete selection_band;
                selection_band = nullptr;
            }
            band_is_lasso = false;
            band_poly.clear();
            if(viewport()) viewport()->update(); // erases the lasso's trace from the foreground
            // do NOT clear here: ApplyBandSelection() already left the right state during the
            // drag (multiple, single, or none). The old ClearMultiSelection() on
            // !MultiSelectionActive() erased precisely the SINGLE selection a band enclosing one
            // figure had just created (handle/bounding box included).
        }
        if(my_animation->current_frame->stick_figures.count()>0
                && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr) // can be null after an undo/redo restore
        {
            if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()>0
                     && my_stick_figure_widget_list->selectedItems().count() == 1)
            {
                // ends a stick rotation at release
                if(my_animation->CurrentFrame()->CurrentStick() && my_animation->CurrentFrame()->CurrentStick()->view)
                    my_animation->CurrentFrame()->CurrentStick()->view->EndRotation();
                my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
                my_stick_figure_widget_list->selectedItems()[0]->setIcon(*my_animation->CurrentFrame()->CurrentStickFigure()->stick_figure_icon);
                my_animation->current_frame->UpdateIcon();
            }
            if(tool == MOVESCENE || tool == ROTATESCENE || tool == SCALESCENE){
                // these tools change every stickfigure of the frame: update each one's icon, not
                // just the selected one's, or the other previews keep their pre-drag look
                for(StickFigure* S: my_animation->current_frame->stick_figures){
                    S->UpdateIcon();
                    S->linked_item->setIcon(*S->stick_figure_icon);
                }
            }
        }
        // the gesture may have moved/rotated/scaled the selection: refit the bounding box
        // (and the handle, if the pivot is at its default) to the figures' new position
        UpdateSelectionDecorations();
        UpdateIkOverlay(); // an edit may have moved a chain's start or target
    }else if(event->button()==Qt::RightButton){
        is_right_pressed = false;
        setTransformationAnchor(QGraphicsView::AnchorViewCenter);
    }else if(event->button()==Qt::MiddleButton){
        is_middle_pressed = false;
        //zoom_lvl = zoom_lvl_buf/zoom_lvl;
        setTransformationAnchor(QGraphicsView::AnchorViewCenter);
    }

    QGraphicsView::mouseReleaseEvent(event);
}

/**
 * @details The body of every drag. Switches on the active `tool` and applies the motion
 * to the model: rotate a stick/subtree (NOTOOL/CLAMP), preview the free end while drawing
 * (DRAW*, StickFigure::PreviewDrawing()), manipulate/elongate/rotate/scale the current
 * stick or figure, or transform the whole frame (MOVESCENE/ROTATESCENE/SCALESCENE). The
 * scene-wide branches rotate/scale every figure about the canvas centre; MOVESCENE and
 * ROTATESCENE use `starting_coord` as the per-step reference (reset every move), while
 * SCALESCENE keeps it as the fixed press point and applies an absolute factor. Independently of the tool, a held right button
 * pans and a held middle button zooms, using `prev_coord` as the previous position.
 */
void MyView::mouseMoveEvent(QMouseEvent *event)
{
    static QPointF prev_coord(0,0);
    MapMyCoords(coord, event->pos());
    if(fast_move_effects && event->buttons() != Qt::NoButton)
        layer_effects_paused = true; // "Fast move": layers paint plain until the release
    // draw mode: a drag with the left button held = a continuous (interpolated) stroke
    if(draw_mode){
        if(draw_tool == DT_SEL_RECT || draw_tool == DT_SEL_LASSO || draw_tool == DT_SEL_POLY || draw_tool == DT_TRANSFORM){
            if(draw_sel_gesture == 6){
                if(viewport()) viewport()->update(); // the live edge follows coord
            } else if(draw_sel_gesture && (event->buttons() & Qt::LeftButton))
                DrawSelMove(coord);
        } else if(draw_shaping && (event->buttons() & Qt::LeftButton)){
            if(viewport()) viewport()->update(); // the preview follows coord
        } else if(draw_adjusting && (event->buttons() & Qt::LeftButton)){
            // right = more, left = less: one size unit per scene unit, 1% of opacity per screen pixel
            const int dx = event->pos().x() - draw_adjust_press_x;
            if(draw_adjusting == ADJUST_SIZE){
                const double zoom = std::hypot(transform().m11(), transform().m12());
                draw_brush_size = qBound(1, draw_adjust_start + qRound(dx / zoom), 500);
            } else
                draw_brush_opacity = qBound(0, draw_adjust_start + dx, 100);
            emit BrushAdjusted();
            UpdateOverlay();
        } else if(draw_stroking && (event->buttons() & Qt::LeftButton)){
            if(draw_tool == DT_MAGNET)
                MagnetDrag(coord);
            else
                PaintStrokeSegment(draw_last_pos, coord);
            draw_last_pos = coord;
        }
        return;
    }
    if(VectorMouseMove(event))
        return;
    if(is_pressed && texture_arrow_gesture)
        DragTextureArrow(coord); // whatever the canvas tool: under a vector tool it is still DRAWVECTOR
    else switch(tool)
    {
        case CLAMP:
        case NOTOOL:
        case DISPLACE:
        {
            if(is_pressed && band_dragging)
            {
                // selection rubber band: a rectangle or a lasso, per stickfig_lasso. A figure is in
                // when an end of one of its sticks falls inside the rectangle or the lasso's polygon
                // (a point test: a horizontal or vertical stick is caught too).
                QList<StickFigure*> touched;
                if(band_is_lasso){
                    band_poly << coord;
                    for(StickFigure *S : my_animation->current_frame->stick_figures){
                        for(StickData *s : S->stick_list){
                            if(band_poly.containsPoint(s->my_line.p1(), Qt::OddEvenFill) ||
                               band_poly.containsPoint(s->my_line.p2(), Qt::OddEvenFill)){
                                touched.append(S);
                                break;
                            }
                        }
                    }
                    if(viewport()) UpdateOverlay(); // the lasso is drawn in drawForeground
                } else if(selection_band != nullptr){
                    QRectF band = QRectF(starting_coord, coord).normalized();
                    selection_band->setRect(band);
                    for(StickFigure *S : my_animation->current_frame->stick_figures){
                        for(StickData *s : S->stick_list){
                            if(band.contains(s->my_line.p1()) || band.contains(s->my_line.p2())){
                                touched.append(S);
                                break;
                            }
                        }
                    }
                } else {
                    break;
                }
                ApplyBandSelection(touched);
                break;
            }
            if(is_pressed && sel_box_gesture == 2){ ApplySelectionRotate(); break; } // box knob
            if(is_pressed && sel_box_gesture == 1){ ApplySelectionScale();  break; } // box scale handle
            if(space_dragging && HasActiveSelection())
            {
                // Space held down: the selection follows the cursor, dragged by its master
                // sticks (spec), incrementally like MOVESCENE, with no click
                QPointF delta = coord - starting_coord;
                starting_coord = coord;
                for(StickFigure *S : SelectedFigures()){
                    if(S->master_stick && !S->stick_list.isEmpty())
                        S->Traslate(delta.x(), delta.y());
                }
                multi_pivot += delta;
                UpdateSelectionDecorations();
                break;
            }
            if(is_pressed && pivot_dragging)
            {
                // dragging the handle (or Ctrl+drag on the empty canvas): moves only the
                // transforms' pivot, not the selection
                multi_pivot = coord;
                // single figure: store the move as the persistent offset from the master
                // (the one place that updates pivot_offset, bug 2). It must come BEFORE
                // UpdateSelectionDecorations, which for a single figure recomputes multi_pivot
                // from master.p1 + pivot_offset.
                if(!MultiSelectionActive()){
                    QList<StickFigure*> sel = SelectedFigures();
                    StickFigure *S = sel.isEmpty() ? nullptr : sel.first();
                    if(S != nullptr && S->master_stick != nullptr)
                        S->pivot_offset = coord - S->master_stick->my_line.p1();
                }
                UpdateSelectionDecorations();
                break;
            }
            if(is_pressed && multi_dragging)
            {
                // drags the whole selection (incrementally like MOVESCENE); the pivot
                // travels with the figures
                QPointF delta = coord - starting_coord;
                starting_coord = coord;
                for(StickFigure *S : multi_selection){
                    if(S->master_stick && S->stick_list.count() > 0)
                        S->Traslate(delta.x(), delta.y());
                }
                multi_pivot += delta;
                UpdateMultiSelectionUI();
                break;
            }
            if(is_pressed && poly_vertex_drag)
            {
                // Ctrl drag: moves every selected vertex (across several polygons/multilines
                // too) by the mouse delta, incrementally like MOVESCENE
                QPointF delta = coord - starting_coord;
                starting_coord = coord;
                for(StickData *s : my_animation->CurrentFrame()->total_sticks){
                    if(!IsVertexStick(s) || !s->view || s->view->selected_vertices.isEmpty())
                        continue;
                    QPolygonF verts = s->view->SceneVertices();
                    for(int idx : s->view->selected_vertices){
                        if(idx >= 0 && idx < verts.length())
                            s->view->EditPolygonPoint(idx, verts[idx] + delta);
                    }
                }
                break;
            }
            if(tool == DISPLACE){
                // never the rotate-drag below: a press moves or turns the drawn shape instead
                if(is_pressed && displace_gesture)
                    DragDisplace(coord);
                break;
            }
            if(is_pressed)
            {
                if(scene()->selectedItems().count() == 1)
                {
                    // find the selected stick by looking its pointer up in the lists
                    StickGraphicsItem* item = (StickGraphicsItem*)scene()->selectedItems()[0];
                    my_animation->UpdateSelection(item->data);

                    //qDebug("selected item %d", idx);
                    // now rotate the stick (the current figure/stick can be null if the selected
                    // item was found in no figure of the frame)
                    if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr &&
                            my_animation->CurrentFrame()->CurrentStick() != nullptr &&
                            my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()>0){

                        StickData *picked = my_animation->CurrentFrame()->CurrentStick();
                        StickData *ik_chain_start = IkChainStart(picked);
                        bool picked_is_master = (picked == my_animation->CurrentFrame()->CurrentStickFigure()->master_stick);
                        // a frozen stick is selected but never rotated. A frozen master's origin
                        // still drags the whole figure (RotateStickFigure()'s translation test)
                        if(picked->frozen){
                            const bool grabs_origin = tool != CLAMP && picked_is_master
                                    && QLineF(coord, picked->my_line.p1()).length() < QLineF(coord, picked->my_line.p2()).length();
                            if(!grabs_origin)
                                break;
                        }
                        // the master ALWAYS moves/rotates the whole figure, even when it belongs
                        // to an IK chain (spec): blocking the normal rotation applies only to the
                        // chain's other members, not to the master
                        if(!picked_is_master && ik_chain_start != nullptr && ik_chain_start->ik_target != nullptr
                                && ik_chain_start->ik_target->ik_role != StickData::IK_TARGET_OFF){
                            // the picked stick belongs to an ACTIVE IK chain: the normal
                            // rotation is blocked for all its members (spec: "it cannot be
                            // rotated normally unless the whole stickfigure rotates"); only the
                            // TARGET answers the drag, and it does so through FABRIK instead of
                            // the standard rotation (spec: "like the MANIPULATE tool, but the
                            // chain follows the movement")
                            if(picked == ik_chain_start->ik_target){
                                // a chain continuing past this end treats it as its master:
                                // that chain's independent end stays put (CaptureIkPins()), and a
                                // stopping one it can no longer reach undoes the step
                                const QList<IkPin> ik_pins = CaptureIkPins(picked);
                                const QList<IkPin> ik_pose = ik_pins.isEmpty() ? QList<IkPin>() : CaptureIkPose(ik_chain_start);
                                SolveIkChain(ik_chain_start, coord);
                                if(RestoreIkPins(ik_pins))
                                    RestoreIkPose(ik_pose);
                                UpdateIkOverlay(); // the marker (cross + line) follows the dragged target
                            }
                            break;
                        }

                        // an independent IK end's free end does not follow any of its ancestors:
                        // put it back after the move and let its chain re-solve to reach it; a
                        // stopping end it can no longer reach undoes the step instead
                        const QList<IkPin> ik_pins = CaptureIkPins(picked);
                        const QList<IkPin> ik_pose = ik_pins.isEmpty() ? QList<IkPin>() : CaptureIkPose(picked);
                        if(tool == CLAMP){
                            if(my_animation->CurrentFrame()->CurrentStick()->view)
                                my_animation->CurrentFrame()->CurrentStick()->view->Rotate(&coord);
                        }
                        else{
                            QList<StickGraphicsItem*> to_rotate;
                            if(my_animation->CurrentFrame()->CurrentStick() == my_animation->CurrentFrame()->CurrentStickFigure()->master_stick){
                                // rotating from the master, only the descendants hooked to its P2
                                // follow: the stepchildren (hooked to the origin, which is also the
                                // rotation's pivot) stay put and still attached
                                for(StickData*s:my_animation->CurrentFrame()->CurrentStick()->children){
                                    if(!s->stepchild && s->view){
                                        to_rotate.append(s->view);
                                    }
                                }
                            }else{
                                for(StickData* s:my_animation->CurrentFrame()->CurrentStick()->children)
                                    if(s->view) to_rotate.append(s->view);
                            }
                            if(my_animation->CurrentFrame()->CurrentStick()->view)
                                to_rotate.append(my_animation->CurrentFrame()->CurrentStick()->view);
                            my_animation->CurrentFrame()->CurrentStickFigure()->RotateStickFigure(&coord,to_rotate,false);
                        }
                        if(RestoreIkPins(ik_pins))
                            RestoreIkPose(ik_pose);
                            //
                    }
                }
            }
            break;
        }
        case DRAW:
        case DRAWCIRCLE:
        case DRAWRECT:
        case DRAWTAPER:
        case DRAWTRAPEZOID:
        case DRAWIMG:
        case DRAWFREEHAND: // yellow preview of the line between the 1st and 2nd click, like a normal DRAW
        case DRAWTEXT:     // same: the spine follows the mouse while the text is empty
        case DRAWVECTOR:   // the skeleton follows the mouse until the second click
        {
        // while drawing, the free end of the line follows the mouse
            if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr && my_animation->CurrentFrame()->CurrentStickFigure() != nullptr)
            {
                if(my_animation->CurrentFrame()->CurrentStickFigure()->draw_count > 0)
                {
                    my_animation->CurrentFrame()->CurrentStickFigure()->PreviewDrawing(&coord);
                }
            }
            else
            {
            }
            break;
        }
        case MANIPULATE:
        {
            if(my_animation->CurrentFrame()->CurrentStickFigure() != nullptr && my_animation->CurrentFrame()->CurrentStick()!=nullptr)
            {
                if(is_pressed){
                    StickData *stick = my_animation->CurrentFrame()->CurrentStick();
                    if(stick->frozen)
                        break; // selected, never manipulated
                    // Alt: only the handle moves, the drawn shape stays where it was when Alt went
                    // down (latched then, so pressing it mid-drag works and nothing drifts). Not
                    // for the plain skeleton types (spec): there Alt is a normal Plastic Move.
                    // Ctrl: the whole chain below follows rigidly, any type, with or without Alt
                    const bool keep_shape = IsHeld(HK_KEEP_SHAPE, event->modifiers())
                            && stick->stick_type != StickData::LINE && stick->stick_type != StickData::TAPER
                            && stick->stick_type != StickData::RECT && stick->stick_type != StickData::CIRCLE;
                    const bool rigid_children = IsHeld(HK_RIGID_CHAIN, event->modifiers());
                    if(keep_shape && !manipulate_keep_shape){
                        manipulate_frame0 = stick->ShapeFrame();
                        manipulate_len0 = stick->my_line.length();
                    }
                    manipulate_keep_shape = keep_shape;
                    // an independent IK end below keeps its free end, as in the rotate drag
                    // (before KeepDrawnShape(), which must see the line a blocked step put back)
                    const QList<IkPin> ik_pins = CaptureIkPins(stick);
                    const QList<IkPin> ik_pose = ik_pins.isEmpty() ? QList<IkPin>() : CaptureIkPose(stick);
                    if(stick->view)
                        stick->view->Manipulate(&coord, rigid_children);
                    if(RestoreIkPins(ik_pins))
                        RestoreIkPose(ik_pose);
                    if(keep_shape){
                        stick->KeepDrawnShape(manipulate_frame0, manipulate_len0);
                        if(stick->view)
                            stick->view->Refresh(0);
                        if(refresh_transform_panel)
                            refresh_transform_panel(stick); // the tab shows the re-solved local set
                    }
                    elongate_spinbox->setValue(stick->my_line.length());
                }
            }
            break;
        }
        case DRAWPOLY:
        case DRAWMULTI:
        {
            StickFigure *fig = my_animation->current_frame->stick_figures.isEmpty()
                    ? nullptr : my_animation->CurrentFrame()->CurrentStickFigure();
            // the base line follows the mouse as for the other DRAW* tools
            if(fig != nullptr && fig->draw_count > 0){
                fig->PreviewDrawing(&coord);
                break;
            }
            StickData *session = PolySessionStick(tool == DRAWPOLY ? StickData::POLYGON
                                                                   : StickData::MULTILINE);
            if(session == nullptr)
                break;
            // dragging an existing vertex
            if(is_pressed && poly_drag_idx >= 0){
                if(poly_drag_needs_undo){
                    // below the drag threshold it is still a click (which reopens the session on
                    // release): only beyond it is the snapshot taken and the vertex moved
                    if((event->pos() - poly_press_pos).manhattanLength() < QApplication::startDragDistance())
                        break;
                    StoreUndo();
                    poly_drag_needs_undo = false;
                }
                session->view->EditPolygonPoint(poly_drag_idx, coord);
                break;
            }
            // live preview: the next vertex follows the mouse before the click
            if(poly_session_active){
                int insert_idx;
                if(tool == DRAWMULTI)
                    insert_idx = session->view->SceneVertices().length(); // extends the tail
                else if(poly_session_extends)
                    insert_idx = session->view->NearestEdgeInsertIndex(coord);
                else
                    insert_idx = session->polygon_points.length();
                // DRAWMULTI: the preview hangs from the vertex the next point will start from
                // (a branch's vertices are always round, the others have the chosen joint)
                session->view->SetPolygonPreview(coord, insert_idx,
                                                 tool == DRAWMULTI ? poly_branch_from : -1,
                                                 poly_branch_from >= 0 ? qint32(StickData::CAP_ROUND)
                                                                       : my_vertex_cap);
            }
            break;
        }
        case DRAW_IK:
        {
            // during creation, the dashed line and the cross follow the mouse
            // until the second click commits (or Esc/tool change cancels)
            StickData *pending = IkPendingStart();
            if(pending != nullptr && ik_preview_line != nullptr){
                ik_preview_line->setLine(QLineF(pending->my_line.p1(), coord));
                ik_preview_cross->setPos(coord);
            }
            break;
        }
        case ROTATE:
        {
            if(is_pressed)
                ApplySelectionRotate(); // same rotation as the transformation box knob
            break;
        }
        case(SCALE):
        {
            if(is_pressed)
                ApplySelectionScale(); // same scale as the transformation box handles
            break;
        }
        case(PANVIEW):
        {
            if(is_pressed){
                // scroll the bars by the exact pixel delta (like ScrollHandDrag): remapping
                // a centre through the transform at every step drifted through rounding
                QPoint delta = event->pos() - view_drag_last;
                view_drag_last = event->pos();
                horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
                verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
            }
            break;
        }
        case(ROTATEVIEW):
        {
            if(is_pressed){
                qreal target = view_rotate_offset + AngleAround(view_pivot_screen, event->pos());
                if(IsHeld(HK_SNAP, event->modifiers()))
                    target = qRound(target / 15.0) * 15.0; // 15° steps of the ABSOLUTE angle
                TurnAndZoomView(target - ViewAngle(), 1);
            }
            break;
        }
        case(ZOOMVIEW):
        {
            if(is_pressed){
                // right/up = zoom in, left/down = zoom out; 200 px of dragging = x2
                QPoint d = event->pos() - view_drag_last;
                qreal target = view_zoom_start * pow(2.0, (d.x() - d.y()) / 200.0);
                if(IsHeld(HK_SNAP, event->modifiers()))
                    target = qRound(target * 10) / 10.0; // 10% steps of the ABSOLUTE level
                target = qBound(0.1, target, 50.0); // ponytail: arbitrary limits, only to avoid degenerating
                TurnAndZoomView(0, target / ViewZoom());
                zoom_lvl = target; // the middle-drag zoom and the reset read this
            }
            break;
        }
        case(MOVESCENE):
        {
            if(is_pressed && !my_animation->current_frame->stick_figures.isEmpty()){
                int dx = -starting_coord.x()+coord.x();
                int dy = -starting_coord.y()+coord.y();
                starting_coord = coord;
                for(StickFigure*S:my_animation->current_frame->stick_figures){
                    //check it is not an empty layer
                    if( S->stick_list.count()>0 && S->master_stick){
                        S->Traslate(dx,dy);
                    }
                }
            }
            break;
        }
        case(ROTATESCENE):
        {
            if(is_pressed && !my_animation->current_frame->stick_figures.isEmpty()){
                QPointF center(W/2,H/2); // centre of the system
                QLineF mouse_to_center_now(coord,center); // line connecting the centre to the mouse
                QLineF mouse_to_center_start(starting_coord,center); // line connecting the centre to the previous mouse position
                float starting_angle = mouse_to_center_start.angle(); // absolute angle of the previous mouse position relative to the centre

                float actual_angle = mouse_to_center_now.angle();// absolute angle of the mouse now relative to the centre
                float angle = actual_angle-starting_angle; // angle increment relative to before
                // normalize the increment: angle() returns a value in [0,360), so crossing
                // 0/360 without this produces a jump of almost a full turn in a single frame
                if(angle>180) angle -= 360;
                else if(angle<-180) angle += 360;
                starting_coord = coord; // the current coordinates are stored for the next iteration
                for(StickFigure*S:my_animation->current_frame->stick_figures){
                    //check it is not an empty layer
                    if( S->stick_list.count()>0 && S->master_stick){
                        QLineF connect_center(center,S->master_stick->my_line.p1()); // line connecting the stick's master to the centre

                        connect_center.setAngle(connect_center.angle()+angle); // rotate it by the increment angle
                        // rotate every single stick
                        for(StickData *s:S->stick_list){

                            if(s->view){
                                s->view->Rotate(angle);
                                s->view->angle_buffer2+=angle; // update the stick's internal angle buffer
                            }
                        }

                        QLineF delta(S->origin_pos_buffer,connect_center.p2()); // translation of the tip of the rotated centre-master line
                        //translate the stickfigure by that amount
                        S->Traslate(delta.dx(),delta.dy());
                        S->origin_pos_buffer = S->master_stick->my_line.p1(); // update the stickfigure's position buffer
                    }
                    }
            }
            break;
        }
        case(SCALESCENE):
        {


            if(is_pressed && !my_animation->current_frame->stick_figures.isEmpty()){
                float scale_amount = 1;
                float dist = 0;
                QPointF center(W/2,H/2);
                float start_dist = QLineF(starting_coord,center).length();
                if(start_dist<1) // avoids a division by (almost) zero if pressed exactly on the centre
                    break;
                dist = QLineF(coord,center).length();
                scale_amount = dist/start_dist;
                for(StickFigure * S:my_animation->current_frame->stick_figures){
                    //check it is not an empty layer
                        if( S->stick_list.count()>0 && S->master_stick){
                        // place the master at center - (center - origin0) * scale_amount: its
                        // press-time offset from the centre [W/2,H/2] (origin_pos_buffer),
                        // scaled. scale_amount is absolute (current vs press distance), so
                        // dx/dy go from where the master is now to that target
                        float dx = 0;
                        float dy = 0;
                        QLineF actual_dist_from_center(S->master_stick->my_line.p1(),center);
                        QLineF original_dist_from_center(S->origin_pos_buffer,center);
                        dx = -original_dist_from_center.dx()*scale_amount+actual_dist_from_center.dx();
                        dy = -original_dist_from_center.dy()*scale_amount+actual_dist_from_center.dy();
                        S->Traslate(dx,dy);
                        for(StickData* s:S->stick_list){
                            if(s->view) s->view->Scale(scale_amount);

                        }
                    }
                }
            }
            break;
        }
        case(ELONGATE):
        {
            if(my_animation->CurrentFrame()->CurrentStickFigure()==nullptr)
                break;
            if(my_animation->CurrentFrame()->CurrentStick() == nullptr)
                break;
            if(is_pressed && !my_animation->CurrentFrame()->CurrentStick()->frozen){
                QLineF new_end_point(my_animation->CurrentFrame()->CurrentStick()->my_line.p1(),coord);
                length_buffer = new_end_point.length();
                my_animation->CurrentFrame()->CurrentStickFigure()->Elongate(coord,my_animation->CurrentFrame()->CurrentStick());
                elongate_spinbox->setValue(length_buffer);
            }
            break;
        }

    }
    if(is_right_pressed){
        setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
        QLineF travel(prev_coord,coord);
        translate(travel.dx(),travel.dy());
    }else if(is_middle_pressed){

        //compute the offset from the centre at the start of the press and the current one
        float dist_from_center0 = QLineF(prev_coord,QPointF(W/2,H/2)).length();
        float dist_from_center1 = QLineF(coord,QPointF(W/2,H/2)).length();

        zoom_lvl_buf = zoom_lvl+(dist_from_center1-dist_from_center0)/(0.5*sqrtf(W*W+H*H)); // zoom_lvl_buf is incremented from the previous value by an amount always less than 1

        scale(zoom_lvl_buf/zoom_lvl,zoom_lvl_buf/zoom_lvl); // the division brings it back to zoom 0, the applied zoom is zoom_lvl_buf
        zoom_lvl = zoom_lvl_buf;
    }
    prev_coord = coord;
    // only during a drag, and only when there is a marker to move: UpdateIkOverlay() repaints the
    // old + new overlay bounds (UpdateOverlay()), still a repaint per mouse move, so it is skipped
    // when nothing on the overlay can have moved
    if(is_pressed && FrameHasIkChain())
        UpdateIkOverlay();
    QGraphicsView::mouseMoveEvent(event);
}
//function used to rescale the whole frame when the entire animation is rescaled
/**
 * @details Scales one frame's figures about the centre of R: each figure is translated
 * so its master keeps its relative offset from the centre, then every stick is scaled
 * by scale_amount (its scale_buffer/width_buffer are refreshed so the scale is applied
 * from the current size). Used by SizeChange()'s REPOSCALE path when the canvas size
 * changes. NOTE: the "Rescale animation" feature this feeds has a known width-only
 * scale-factor bug (see CLAUDE.md "Known unresolved items").
 */
void MyView::ScaleFrame(Frame* F, float scale_amount, QRectF R){
    QPointF center(R.width()/2,R.height()/2);
    if(F->stick_figures.isEmpty())
        return;
    for(StickFigure * S:F->stick_figures){
        if(!S->stick_list.isEmpty()){
            QLineF actual_dist_from_center(S->master_stick->my_line.p1(),center);
            float dx =-(scale_amount-1)*actual_dist_from_center.dx();
            float dy =-(scale_amount-1)*actual_dist_from_center.dy();
            S->Traslate(dx,dy);
            for(StickData* s:S->stick_list){
                if(s->view){
                    s->view->scale_buffer = s->my_line.length();
                    s->view->width_buffer = s->pen.widthF();
                    s->view->Scale(scale_amount);
                }
            }
        }

    }
}
/**
 * @details Thin pass-through to Animation::SetupFrame() (which also inserts the list
 * row and shifts the following frame numbers). Kept as a member so the add-frame button
 * in widget.cpp and RestoreFrameSnapshot() (undo of a delete / redo of an add) share
 * one entry point.
 */
Frame* MyView::SetUpFrame(int pos){
    return my_animation->SetupFrame(pos);
}
/**
 * @details The view/list half of deleting a frame: takes its list row, calls
 * Animation::DeleteFrame() for the model half, then renumbers every later frame's
 * number and list label so the sequence stays contiguous. Used by the delete-frame
 * button (widget.cpp) and by RestoreFrameSnapshot() (undo of an add / redo of a delete).
 */
void MyView::DeleteFrame(Frame* frame){
    int frame_num = frame->frame_number;
    my_frame_widget_list->takeItem(my_frame_widget_list->row(frame->linked_item));
    my_animation->DeleteFrame(frame);
    my_frame_widget_list->clearSelection();
    for(Frame *f: my_animation->frame_list){
        if(f->frame_number>frame_num){
            f->frame_number--;
            f->UpdateLabel(); // the number is baked into the preview, see Frame::UpdateLabel()
        }
    }
    if(my_animation->current_frame != nullptr) // last frame deleted: nothing to select
        my_animation->current_frame->linked_item->setSelected(true);
}
/**
 * @details The layer list rows are the only QListWidgetItems a StickFigure
 * can own (see PopulateLiveFrame()), and until now nobody reset the linked_item of
 * those that lost them: every frame visited and then left kept DANGLING pointers, which
 * went unnoticed only because Animation::DeleteFrame() re-reads them solely for
 * `frame == current_frame`, i.e. — normally — for the displayed frame, whose rows really
 * exist. "Normally" is not always: Animation::DeleteFrame() itself reassigns
 * current_frame, so inside a deletion loop (FrameBatchUndoCommand::Remove())
 * the current becomes a frame that is NOT displayed, and deleting it passed an already
 * destroyed QListWidgetItem to QListWidget::row() — segfault. It is reset where the rows die, so the
 * pointer can never outlive the object.
 */
void MyView::ClearLayerRows()
{
    if(my_animation->current_frame != nullptr){
        for(StickFigure *S:my_animation->current_frame->stick_figures)
            S->linked_item = nullptr;
    }
    my_stick_figure_widget_list->clear();
}
// routine to switch from one frame to another: empties the scene, empties the widget lists, repopulates both, updates onion skins and selections
/**
 * @details The single frame-switch routine (frame list slot in widget.cpp, undo/redo
 * via RestoreFrameSnapshot(), file load in mymainwindow.cpp and playback all reach it).
 * It detaches the old frame's views/handles from the scene, clears the layer list, then
 * for the new frame: gives every stick a live view — reattaching an existing one or
 * building it with FramePresenter::AttachView() for a just-loaded frame that has none —
 * rebuilds the layer list, restores selection and (outside playback) refreshes onion
 * skins and the frame thumbnail.
 */
void MyView::MoveToFrame(Frame* frame){
    // any frame change closes the drawing session first: finalize on the
    // CURRENT frame (draw_target lives there) before switching to another, avoiding dangling pointers.
    // No-op when not in draw mode; the UI callers already exit before StoreUndo
    if(draw_mode)
        ExitDrawMode();
    // a real frame change leaves vector mode and drops the anchor selection of the frame being
    // left; an undo/redo restores the CURRENT frame through here and keeps both, like the pen
    if(frame != my_animation->current_frame){
        if(!IsMorphTool(vector_tool)) // posing goes frame after frame: a morph tool stays
            ExitVectorMode();
        ClearVectorSelections();
    }
    LeaveFrame();
    EnterFrame(frame);
}

/// @details Split out of MoveToFrame() so ActivateDocument() can leave a document's current frame
/// without entering another frame of the same document.
void MyView::LeaveFrame(){
    // a frame change invalidates the polygon session and the vertex selection (UI state
    // of the frame being left); the flags alone hold no pointers, resetting them is enough
    poly_session_active = false;
    poly_session_extends = false;
    poly_drag_idx = -1;
    poly_vertex_drag = false;
    ClearMultiSelection(); // the multi-selection lapses on frame change (spec)
    // same for any half-done IK chain creation: no CancelIkDrawing() here
    // (it would touch the ik_role of a stick of the frame about to be left), only the
    // session state and the preview items (otherwise orphaned on the scene)
    ik_drawing = false;
    ClearIkPreviewItems();
    // remove all the sticks from the scene
    auto current_scene = scene();
    if(my_animation->frame_list.count()>=1){
        // every edit happens on the current frame, so the frame being left (or restored, on an
        // undo/redo) is the one whose cached onion ghost may be stale — if anything happened
        // to it since it was entered (edit_serial)
        if(edit_serial != entered_serial)
            MarkFrameEdited(my_animation->current_frame);
        for(StickFigure *S:my_animation->current_frame->stick_figures){
            RemoveHandles(S);
            // the layer group dies with the frame change, its views turn top-level and leave below
            // (never removeItem() a group: StickFigure::DropLayerGroup()); SyncLayerEffects() at
            // the end rebuilds the new frame's, and a revisit of this one rebuilds this one's
            S->DropLayerGroup();
            for(StickData * s: S->stick_list){
               // scene() of the item, not scene()->items().contains(): that built and sorted the
               // list of every item in the scene once per stick
               if(s->view && s->view->scene() == current_scene)
                    current_scene->removeItem(s->view);
            }


        }
    }
    // remove the elements from the widget list (resetting the linked_items that are about to die)
    ClearLayerRows();
}

/// @details The second half of MoveToFrame(); ActivateDocument() enters the incoming document's
/// current frame through it, the outgoing document's frame having been left by LeaveFrame().
void MyView::EnterFrame(Frame *frame){
    auto current_scene = scene();
    // make sure every stick of the new frame has a view BEFORE AddHandles() below:
    // a frame just loaded from file (attach_to_scene=false) doesn't have one yet, a frame
    // visited before does, it only needs re-attaching to the scene
    // every stick, not num_of_items of them: that count lags a just-drawn stick until the next
    // StoreUndo() (UpdateFrameOrder()), and a frame copied or saved in between carried the stale
    // count, so its last stick never came back on the canvas
    for(StickData *s : frame->total_sticks)
    {
        if(s->view)
            current_scene->addItem(s->view);
        else
            FramePresenter::AttachView(s, current_scene);
    }

    // add all the stickfigures of the new frame to the widget list
    for(StickFigure *S:frame->stick_figures)
    {
        QListWidgetItem * added_item = new QListWidgetItem(my_stick_figure_widget_list);
        QVariant new_data(QVariant::fromValue(S));
        added_item->setData(Qt::UserRole,new_data);
        added_item->setData(Qt::DisplayRole,S->name);
        added_item->setIcon(*S->stick_figure_icon);
        S->linked_item = added_item;
        my_stick_figure_widget_list->addItem(S->linked_item);
        // add to the scene
        if(!play_back){
            S->UpdateBoundingRects();
            AddHandles(S); // the icons are rendered by QueueFrameIcons() below
        }
    }
    current_scene->clearSelection();
    my_animation->current_frame = frame;

    // update the current frame; if starting from an initial situation, force the first stickfigure
    if(frame->current_stick_figure !=nullptr){
        if(frame->current_stick_figure->current_stick!=nullptr){
            frame->SelectStick(frame->current_stick_figure,frame->current_stick_figure->current_stick);
        }
        else{
            ArrowSelection();
        }
    }
    else if(frame->stick_figures.count() == 1 && frame->stick_figures[0]->stick_list.isEmpty()){
        my_animation->CurrentFrame()->CurrentStickFigure() = frame->stick_figures[0];
        my_animation->UpdateSelection(my_animation->CurrentFrame()->CurrentStickFigure());
    }else{
        ArrowSelection();
    }

    if(!play_back)
    {
        UpdateOnionSkins();//update the onion skins
    }
    // if we are not in playback mode, update the selections in the widget lists and the icons
    if(play_back == false){
        // EXPLICIT ClearAndSelect: QListWidgetItem::setSelected() clears the previous
        // selection only in SingleSelection (Qt takes a different branch per mode —
        // measured), and since the list became ContiguousSelection the frame left stayed
        // selected next to the new one — very visible when duplicating a frame. A
        // frame change ALWAYS defines a new single-element selection: the
        // multiple selection is extended with shift+click, which doesn't go through here
        // (Widget::on_frameListWidget_itemClicked() exits earlier)
        my_frame_widget_list->setCurrentItem(my_animation->current_frame->linked_item,
                                            QItemSelectionModel::ClearAndSelect);
        // no guard on stick_figures.isEmpty(): UpdateIcon() already handles an empty
        // frame correctly (fills it with white), without it a newly created frame was left without a
        // preview instead of showing a white canvas
        if(!my_animation->frame_list.isEmpty())
            QueueFrameIcons();
        UpdateSelectionDecorations(true); // handle + bounding box of the current figure
    }
    // not Frame::Refresh(): its remove/re-add of every view, done to restack them in total_sticks
    // order, is what the attach loop above has just done
    for(StickFigure *S : frame->stick_figures)
        S->Refresh(0);
    frame->SyncLayerEffects();
    UpdateIkOverlay(); // the new frame may have its own IK chains to mark
    entered_serial = edit_serial; // the refreshes above are no edit
    emit SelectionChanged();
}

/// @details Called where a frame changes: at frame leave when edit_serial moved since it was
/// entered, and by the paths that edit frames that are not current (SizeChange()).
void MyView::MarkFrameEdited(Frame *frame)
{
    frame->content_version++;
    frame->onion_dirty = true;
}
/// @details Queued like QueueLayerSync(): scrubbing through frames (a held arrow key, a drag
/// along the frame list) renders the thumbnails of the frame it stops on, not of every frame it
/// passes. Whatever frame is current when the event loop gets here is the one rendered.
void MyView::QueueFrameIcons()
{
    if(frame_icons_queued)
        return;
    frame_icons_queued = true;
    QMetaObject::invokeMethod(this, [this](){
        frame_icons_queued = false;
        Frame *frame = my_animation->current_frame;
        if(frame == nullptr || my_animation->frame_list.isEmpty() || play_back)
            return;
        // the thumbnails depend on the frame's content and the scene rect only: a frame entered
        // again with neither changed keeps them. An undo that rebuilt this frame moved edit_serial
        // after MoveToFrame() (indexChanged fires once undo() returns); a rebuilt figure has no icon
        bool stale = frame->icons_version != frame->content_version
                || frame->icons_scene_rect != scene()->sceneRect() || edit_serial != entered_serial
                || frame->frame_icon == nullptr || frame->frame_icon->isNull();
        for(StickFigure *S : frame->stick_figures)
            stale = stale || S->stick_figure_icon == nullptr || S->stick_figure_icon->isNull();
        if(!stale)
            return;
        for(StickFigure *S : frame->stick_figures)
            S->UpdateIcon();
        frame->UpdateIcon();
        frame->icons_version = frame->content_version;
        frame->icons_scene_rect = scene()->sceneRect();
    }, Qt::QueuedConnection);
}
/// @details Queued, so the views added by one gesture or refresh are grouped together, once.
void MyView::QueueLayerSync()
{
    if(layer_sync_queued)
        return;
    layer_sync_queued = true;
    QMetaObject::invokeMethod(this, [this](){
        layer_sync_queued = false;
        if(my_animation->current_frame != nullptr && !my_animation->frame_list.isEmpty())
            my_animation->current_frame->SyncLayerEffects();
    }, Qt::QueuedConnection);
}
/// @details The layers were painted plain during the drag (LayerEffect::draw()); updating each
/// group makes the next repaint compose them again, once, with the drag's final state.
void MyView::ResumeLayerEffects()
{
    if(!layer_effects_paused)
        return;
    layer_effects_paused = false;
    if(my_animation->current_frame == nullptr || my_animation->frame_list.isEmpty())
        return;
    for(StickFigure *S : my_animation->current_frame->stick_figures)
        if(S->layer_group != nullptr)
            S->layer_group->update();
}

/// @details Records what this repaint exposes before the scene is painted: Qt skips the items
/// outside it, which LayerEffect::draw() must know to tell a complete layer from a partial one.
void MyView::paintEvent(QPaintEvent *event)
{
    exposed_region = event->region();
    StickGraphicsItem::CheckCachedViews(); // no cached stick may outlive what it shows
    QGraphicsView::paintEvent(event);
}
// routine to compute the onion skins: first delete them, redraw them on an image, and add the image to the scene
/**
 * @details Rebuilds the faded "ghosts" of the frames before the current one. Old onion
 * pixmaps are removed and freed, then the previous N frames (N = onion_skin_sb spinbox,
 * capped at frame_number) are each shown as a pixmap whose opacity grows towards
 * the current frame. The pixmap is cached on the Frame and rendered again (RenderOnionSkin())
 * only when Frame::onion_dirty is set or the scene rect changed, so a frame switch usually
 * renders one ghost (the frame just left) instead of N. Frames outside the shown range drop
 * their cache.
 */
void MyView::UpdateOnionSkins(){
    // empty the old image buffers stored in the previous for loop: delete takes each off the
    // scene, if SceneRemover() has not already
    qDeleteAll(onion_skins);
    onion_skins.clear();
    if(onion_skin_sb->value()==0 || my_animation->current_frame->frame_number == 0)
        return;
    // read from the spinbox the number of onion skins needed
    int skin_num = onion_skin_sb->value();
    float opacity_val = 0;
    if(my_animation->current_frame->frame_number<skin_num)
    {
        skin_num = my_animation->current_frame->frame_number;
    }
    const int first = my_animation->current_frame->frame_number-skin_num;
    const int last = my_animation->current_frame->frame_number; // exclusive
    // only the frames on show keep a ghost: a cache on every visited frame would grow with the
    // animation (up to a canvas-sized pixmap per frame). The current frame keeps its own too
    // (i == last): stepping forward shows it next, and if it was not edited it is still right
    for(int i = 0; i < my_animation->frame_list.count(); i++){
        Frame *f = my_animation->frame_list[i];
        if((i < first || i > last) && !f->onion_pixmap.isNull()){
            f->onion_pixmap = QPixmap();
            f->onion_dirty = true;
        }
    }
    for(int i = first; i < last; i++){
        Frame *ghost = my_animation->frame_list[i];
        // the previous frames rarely change between two frame switches: only a dirty one (see
        // Frame::onion_dirty) is rendered again
        if(ghost->onion_dirty || ghost->onion_scene_rect != scene()->sceneRect())
            RenderOnionSkin(ghost);
        // the older the onion skin the more transparent, the closer to the current frame the more opaque
        opacity_val += 0.5/skin_num;
        if(ghost->onion_pixmap.isNull())
            continue;
        QGraphicsPixmapItem* item = new QGraphicsPixmapItem(ghost->onion_pixmap);
        item->setOffset(ghost->onion_offset);
        item->setOpacity(opacity_val);
        item->setZValue(0);
        onion_skins.append(item);
        scene()->addItem(item);
    }
}

/**
 * @details Draws the frame from Clone()d StickData wrapped in throwaway views on a private
 * scene (these sticks are LIVE when the frame was visited: wrapping the data itself would steal
 * the real view's back-pointer, see StickFigure::UpdateIcon()), with the parent relinked, which is
 * where an ancestor's global transform comes from. Only the figures' footprint is rendered, not
 * the whole scene. The render scene is cleared BEFORE the clones are freed (~StickGraphicsItem()
 * reads data->view).
 */
void MyView::RenderOnionSkin(Frame *frame){
    QGraphicsScene render_scene; // dummy scene to render the onion skin on
    render_scene.setSceneRect(scene()->sceneRect());
    QList<StickData*> render_clones = CloneForRender(frame->total_sticks);
    for(StickData *clone : render_clones){
        StickGraphicsItem *ghost_view = new StickGraphicsItem(clone);
        ghost_view->onion_render = true; // grey pen, grayscale images; set before it joins a scene
        render_scene.addItem(ghost_view);
    }
    frame->onion_pixmap = QPixmap();
    QRect bounds = render_scene.itemsBoundingRect().intersected(render_scene.sceneRect()).toAlignedRect();
    if(!bounds.isEmpty()){
        // premultiplied: it is the format the raster engine paints in, plain ARGB32
        // sent every span through a conversion (and QPixmap::fromImage did another one)
        QImage render_img(bounds.size(), QImage::Format_ARGB32_Premultiplied);
        render_img.fill(Qt::transparent);
        QPainter painter(&render_img);
        render_scene.render(&painter, QRectF(), bounds);
        painter.end();
        frame->onion_pixmap = QPixmap::fromImage(std::move(render_img));
    }
    frame->onion_offset = bounds.topLeft();
    frame->onion_scene_rect = scene()->sceneRect();
    frame->onion_dirty = false;
    render_scene.clear(); // destroy the rendering views BEFORE freeing the cloned data
    qDeleteAll(render_clones);
}
/**
 * @brief Single QUndoCommand shape covering every undoable edit (REFACTOR_PLAN.md
 *        Phase 4's permitted simplification: one generic snapshot command instead of
 *        one subclass per user action).
 *
 * @details The mutation itself is never re-run through this class — it already
 * happened inline in the caller, exactly as before Phase 4 (a mouse drag, a button
 * handler, a slider callback). This command only *records* that edit so it can be
 * reverted/reapplied later:
 * - The constructor captures `before_` (the live frame, right before the caller's
 *   mutation runs) — this is what `StoreUndo()` used to push directly.
 * - `redo()`'s FIRST call (made automatically by `QUndoStack::push()`, before the
 *   caller's mutation has even run yet) is a deliberate no-op — there is nothing to
 *   reapply on first push, the caller's own code performs the edit right after.
 * - `undo()`'s FIRST call captures `after_` lazily (the live frame now holds
 *   whatever the edit produced, since it ran normally) before restoring `before_`.
 *   This mirrors the pre-Phase-4 design exactly: the old code only ever captured a
 *   "redo" snapshot at the moment `undoRedo()` actually needed one, never eagerly.
 * - Every subsequent `redo()`/`undo()` call is a pure, symmetric snapshot restore.
 */
class FrameUndoCommand : public QUndoCommand
{
public:
    FrameUndoCommand(MyView *view, int command_tag)
        : view_(view), command_tag_(command_tag)
    {
        before_ = ExtractFrameData(*view_->my_animation->current_frame);
        // the multi-selection travels with the snapshot as row indices (the pointers
        // to the figures die in the restore): undo/redo restore it as it was
        selection_before_ = view_->MultiSelectionIndices();
    }
    ~FrameUndoCommand() override
    {
        delete before_;
        delete after_;
    }
    void redo() override
    {
        if(is_first_redo_){
            is_first_redo_ = false;
            return;
        }
        view_->RestoreFrameSnapshot(command_tag_, MODE_REDO, after_);
        view_->SetMultiSelectionByIndices(selection_after_);
    }
    void undo() override
    {
        if(after_ == nullptr){
            after_ = ExtractFrameData(*view_->my_animation->current_frame);
            selection_after_ = view_->MultiSelectionIndices();
        }
        view_->RestoreFrameSnapshot(command_tag_, MODE_UNDO, before_);
        view_->SetMultiSelectionByIndices(selection_before_);
    }
private:
    MyView *view_;
    int command_tag_;
    FrameData *before_ = nullptr;
    FrameData *after_ = nullptr;
    QList<int> selection_before_;
    QList<int> selection_after_;
    bool is_first_redo_ = true;
};

/**
 * @brief Undo entry for a contiguous BLOCK of frames appearing or disappearing at once,
 *        as ONE step: the inbetweens of MyView::GenerateInbetweens(), a multi-frame
 *        paste (MyView::InsertFrames()) or a multi-frame delete (MyView::DeleteFrames()).
 *
 * @details FrameUndoCommand above covers exactly one frame, so it cannot express any of
 * these; this command owns the N ready-made FrameData snapshots instead and is a
 * textbook QUndoCommand (unlike FrameUndoCommand, the mutation is NOT performed inline
 * by the caller): `QUndoStack::push()` calls redo() and that is what actually inserts —
 * or removes — the frames, so undo/redo are perfectly symmetric. The two directions are
 * the same pair of routines with `inserting_` deciding which way round they run, since
 * "undo an insertion" and "do a deletion" are the same operation; the snapshots are what
 * a deletion is restored FROM, and are cheap to keep (QImage is copy-on-write, so a
 * snapshot shares its pixels with the live sticks — see CLAUDE.md "Images are shared").
 * Frames outside the block are never touched by either direction.
 */
class FrameBatchUndoCommand : public QUndoCommand
{
public:
    /**
     * @param view the canvas whose animation is edited.
     * @param first_index index the first frame of the block occupies.
     * @param snapshots one snapshot per frame of the block, in order; taken over by this
     *        command and freed in its destructor.
     * @param inserting true → redo() inserts the block (paste, inbetweens), false →
     *        redo() removes it (multi-frame delete).
     */
    FrameBatchUndoCommand(MyView *view, int first_index, const QList<FrameData*> &snapshots,
                          bool inserting)
        : view_(view), first_index_(first_index), snapshots_(snapshots), inserting_(inserting)
    {
    }
    ~FrameBatchUndoCommand() override
    {
        qDeleteAll(snapshots_);
    }
    void redo() override
    {
        if(inserting_)
            Insert();
        else
            Remove();
    }
    void undo() override
    {
        if(inserting_)
            Remove();
        else
            Insert();
    }
private:
    /// Rebuilds the block at first_index_, one live frame per snapshot, and shows the first.
    void Insert()
    {
        for(int i = 0; i < snapshots_.count(); i++){
            Frame *added = view_->SetUpFrame(first_index_ + i);
            // PopulateLiveFrame() copies frame_number FROM the data onto the live frame, overwriting
            // what SetUpFrame() has just given it: align the snapshot with the position
            // it is entering (for a paste the saved number is the origin's)
            snapshots_[i]->frame_number = first_index_ + i;
            // attach_to_scene = false on purpose: with true the sticks of ALL the frames
            // of the block would end up on the scene together, and MoveToFrame() removes only
            // those of ONE frame. Same scheme as the load from file: the views are created by
            // MoveToFrame() (FramePresenter::AttachView) for the displayed frame only
            PopulateLiveFrame(added, *snapshots_[i], false, false);
            added->UpdateIcon(); // the preview, instead, is needed right away: the frame doesn't go through MoveToFrame
        }
        // show the first frame of the block, so the effect of the operation is visible
        view_->MoveToFrame(view_->my_animation->frame_list[first_index_]);
    }
    /// Deletes the block again and shows the frame that preceded it (or the first surviving one).
    void Remove()
    {
        // Animation::DeleteFrame() cleans up the layer list rows for current_frame only,
        // but it is itself what reassigns current_frame on every iteration: from the
        // second one on the current is NO LONGER the displayed frame, and its figure has no
        // real rows. The rows are removed here, all at once and while the pointers are
        // still consistent (here the current is necessarily the displayed frame), so no iteration
        // of the loop can pass one to QListWidget::row(); the MoveToFrame() at the end
        // rebuilds them for the frame that remains
        view_->ClearLayerRows();
        // from last to first: deleting a later frame doesn't shift the indices of
        // the earlier ones, so first_index_+i stays valid on every iteration
        for(int i = snapshots_.count()-1; i >= 0; i--)
            view_->DeleteFrame(view_->my_animation->frame_list[first_index_ + i]);
        // the frame before the block, which always exists except when the block started at 0
        int show = qBound(0, first_index_ - 1, (int)view_->my_animation->frame_list.count()-1);
        view_->MoveToFrame(view_->my_animation->frame_list[show]);
    }
    MyView *view_;
    int first_index_;
    QList<FrameData*> snapshots_;
    bool inserting_;
};

/**
 * @details Thin push of a FrameBatchUndoCommand in the inserting direction — the command's
 * own redo(), which `QUndoStack::push()` calls, is what creates the frames. Shared by the
 * multi-frame paste (widget.cpp) and by GenerateInbetweens().
 */
void MyView::InsertFrames(int insert_at, const QList<FrameData*> &snapshots)
{
    if(snapshots.isEmpty())
        return;
    undo_stack->push(new FrameBatchUndoCommand(this, insert_at, snapshots, true));
}

/**
 * @details Snapshots the whole block BEFORE anything is removed (that is what an undo
 * restores it from) and hands it to FrameBatchUndoCommand in the removing direction, whose
 * redo() performs the deletion. Refuses to empty the animation: at least one frame must
 * survive, exactly like the single-frame delete button.
 */
bool MyView::DeleteFrames(int first_index, int count)
{
    if(count < 1 || first_index < 0 || first_index + count > my_animation->frame_list.count())
        return false;
    if(count >= my_animation->frame_list.count())
        return false;
    QList<FrameData*> snapshots;
    for(int i = 0; i < count; i++)
        snapshots.append(ExtractFrameData(*my_animation->frame_list[first_index + i]));
    undo_stack->push(new FrameBatchUndoCommand(this, first_index, snapshots, false));
    return true;
}

/**
 * @details Replaces the pre-Phase-4 `undoRedo()`'s dispatch body verbatim, just
 * driven by a QUndoCommand's before/after snapshot instead of a popped buffer entry.
 * No flag needed here anymore: `Frame::ClearFrame()` and `~StickFigure()` each own
 * exactly the cleanup they perform, so nothing needs to skip work for the other.
 */
void MyView::RestoreFrameSnapshot(int command_tag, int mode, FrameData *snapshot)
{
    // an undo/redo rebuilds the frame's sticks: any polygon session or
    // drag in progress referred to objects that are about to disappear
    poly_session_active = false;
    poly_session_extends = false;
    poly_drag_idx = -1;
    poly_vertex_drag = false;
    vec_gesture = VG_NONE; // a vector drag in progress named anchors of the stick being rebuilt
    ClearMultiSelection(); // the selected figures are about to be rebuilt
    ik_drawing = false; // same for a half-done IK chain creation: see MoveToFrame()
    ClearIkPreviewItems();
    // if it is an undo of an addframe, or a redo of a deleteframe, a frame must be removed
    if((command_tag == CMD_ADDFRAME && mode == MODE_UNDO)||
            (command_tag == CMD_DELETEFRAME && mode == MODE_REDO)){
        // frame deletion routine
        DeleteFrame(my_animation->current_frame);
        // empty the frame to populate with the buffer and repopulate it from the snapshot,
        // really attaching the sticks to the scene (the target is the REAL frame)
        my_animation->frame_list[snapshot->frame_number]->ClearFrame();
        PopulateLiveFrame(my_animation->frame_list[snapshot->frame_number],*snapshot,true,true);
        // move to that frame
        MoveToFrame(my_animation->frame_list[snapshot->frame_number]);
    }
    // if it is an undo of a move
    else if(command_tag == CMD_MOVETOFRAME){
        //empty the destination frame and populate it with the snapshot
        my_animation->frame_list[snapshot->frame_number]->ClearFrame();
        PopulateLiveFrame(my_animation->frame_list[snapshot->frame_number],*snapshot,true,true);
        // move to the destination frame
        MoveToFrame(my_animation->frame_list[snapshot->frame_number]);
    }
    // if it is an undo of a deleteframe or a redo of an addframe, a frame must be added
    else if((command_tag == CMD_DELETEFRAME && mode == MODE_UNDO)||
            (command_tag == CMD_ADDFRAME && mode == MODE_REDO)){
        // frame addition routine
        Frame* added_frame = SetUpFrame(snapshot->frame_number);
        PopulateLiveFrame(added_frame,*snapshot,true,true);
        // move to the destination
        MoveToFrame(added_frame);
    }
    else{
        my_animation->current_frame->ClearFrame();
        SceneRemover(scene());
        PopulateLiveFrame(my_animation->current_frame,*snapshot,true,true);
        MoveToFrame(my_animation->current_frame);
    }
}

/**
 * @details Captures the pre-edit snapshot and pushes it: `QUndoStack::push()` also
 * calls `redo()` once (a deliberate no-op here, see FrameUndoCommand) and — if the
 * stack's current index wasn't at the top (the user had undone something and then
 * made a fresh edit instead of redoing) — automatically discards the now-stale redo
 * history. `QUndoStack` does that as part of `push()`.
 */
void MyView::StoreUndo(int command){
    if(my_animation->frame_list.isEmpty())
    {
        return;
    }
    UpdateFrameOrder(my_animation->CurrentFrame());
    undo_stack->push(new FrameUndoCommand(this, command));
}

/**
 * @details Validates first and modifies nothing until every check passes (the caller only
 * gets a message back), then builds the N snapshots and hands them to
 * InsertFrames(), whose FrameBatchUndoCommand::redo() — run by `undo_stack->push()` — is
 * what actually inserts the frames. Each snapshot starts as a Clone() of the base frame, so
 * everything that cannot be interpolated (stick types, images, text, IK roles, layer names,
 * the draw `order`) comes from a real frame. InterpolateStickData() then blends each stick
 * at t = i/(N+1): the line, z, pen width, solid pen/brush colours, img_* scales/offset/angle
 * offset, local/global StickXf (flips switch at t = 0.5), polygon points, vertex widths and
 * curvatures, compatible vector shapes and morph rigs. Each layer's option values are blended
 * by InterpolateLayerOptions() (its on/off switches stay the base's). t never reaches 0 or 1,
 * so no generated frame duplicates a keyframe.
 */
QString MyView::GenerateInbetweens(int start_index, int count)
{
    // BEFORE validating: ExitDrawMode() finalizes (and may delete, if nothing was painted)
    // the freehand stick of the current frame, which is one of the two keyframes. Closing it
    // after the checks would make them stale, and the two stick lists would be paired
    // by index after an upstream removal
    ExitDrawMode();
    QList<Frame*> &frames = my_animation->frame_list;
    if(count < 1)
        return tr("The number of inbetweens to generate must be at least 1.");
    if(start_index < 0 || start_index + 1 >= frames.count())
        return tr("Both frames must exist: there is no frame on that side of the selected one.");
    Frame *start_frame = frames[start_index];
    Frame *end_frame = frames[start_index + 1];
    if(start_frame->stick_figures.count() != end_frame->stick_figures.count()){
        return tr("Frames %1 and %2 have a different number of stickfigures (%3 and %4).")
                .arg(start_frame->frame_number).arg(end_frame->frame_number)
                .arg(start_frame->stick_figures.count()).arg(end_frame->stick_figures.count());
    }
    for(int f = 0; f < start_frame->stick_figures.count(); f++){
        StickFigure *from_figure = start_frame->stick_figures[f];
        StickFigure *to_figure = end_frame->stick_figures[f];
        if(from_figure->stick_list.count() != to_figure->stick_list.count()){
            return tr("Stickfigure %1 has a different number of sticks in the two frames (%2 and %3).")
                    .arg(f).arg(from_figure->stick_list.count()).arg(to_figure->stick_list.count());
        }
        for(int s = 0; s < from_figure->stick_list.count(); s++){
            if(from_figure->stick_list[s]->stick_type != to_figure->stick_list[s]->stick_type){
                return tr("Stick %1 of stickfigure %2 is not of the same type in the two frames.")
                        .arg(s).arg(f);
            }
            // vector shapes interpolate only between identical structures (spec): only the
            // movement of their anchors and handles can be inbetweened
            if(from_figure->stick_list[s]->stick_type == StickData::VECTOR
                    && !VectorShapesCompatible(from_figure->stick_list[s]->vector_shapes,
                                               to_figure->stick_list[s]->vector_shapes)){
                return tr("The vector stick %1 of stickfigure %2 has different shapes in the two frames: "
                          "both frames need the same number of shapes, and each shape the same number "
                          "of vertices and the same open/closed state.").arg(s).arg(f);
            }
        }
    }
    UpdateFrameOrder(my_animation->CurrentFrame()); // the base's z-order must be a valid permutation
    // "a copy of the current frame" (spec): from the UI the current one is always one of the two
    // ends; the fallback to the start frame covers a caller passing other indices,
    // and it is in any case structurally identical to the other end per the checks above
    Frame *base_frame = (my_animation->CurrentFrame() == end_frame) ? end_frame : start_frame;
    FrameData *base = ExtractFrameData(*base_frame);
    QList<FrameData*> snapshots;
    for(int i = 1; i <= count; i++){
        FrameData *inbetween = base->Clone();
        inbetween->name.clear(); // the generated frames are born without a name, not with the base's name
        float t = float(i)/float(count + 1);
        for(int f = 0; f < inbetween->stick_figures.count(); f++){
            for(int s = 0; s < inbetween->stick_figures[f]->stick_list.count(); s++){
                InterpolateStickData(*inbetween->stick_figures[f]->stick_list[s],
                                     *start_frame->stick_figures[f]->stick_list[s],
                                     *end_frame->stick_figures[f]->stick_list[s], t);
            }
            // numbers and colours only: the switches stay the base frame's (user spec)
            InterpolateLayerOptions(inbetween->stick_figures[f]->layer_options,
                                    start_frame->stick_figures[f]->layer_options,
                                    end_frame->stick_figures[f]->layer_options, t);
        }
        snapshots.append(inbetween);
    }
    delete base;
    InsertFrames(start_index + 1, snapshots);
    return QString();
}
/**
 * @details Renumbers the z-order `order` field of every stick in the current frame to
 * its list position and refreshes `num_of_items`. The `f` parameter is retained for
 * call-site compatibility but the routine always operates on the current frame.
 */
void MyView::UpdateFrameOrder(Frame* f){
    Q_UNUSED(f); // retained for call-site compatibility; always operates on the current frame
    int j = 0;
    for(StickData*s:my_animation->CurrentFrame()->total_sticks)
    {
        s->order = j;
        j++;
    }
    my_animation->CurrentFrame()->num_of_items = my_animation->CurrentFrame()->total_sticks.length();
}

/**
 * @details Puts each stick's two endpoint handles (StickGraphicsItem::stick_handle[])
 * on the scene, painting the master's origin handle green so the figure's root is easy
 * to spot. Sticks without a live view are skipped. Paired with RemoveHandles(); called
 * whenever a figure becomes editable on screen (MoveToFrame(), split/merge, load).
 */
void MyView::AddHandles(StickFigure *S)
{
    for(StickData*s:S->stick_list){
        if(!s->view) continue;
        scene()->addItem(s->view->stick_handle[0]);
        scene()->addItem(s->view->stick_handle[1]);
        if(s == S->master_stick){
            s->view->stick_handle[0]->setBrush(QBrush(Qt::green));
            s->view->stick_handle[0]->setZValue(101);
        }
    }
}

/**
 * @details Takes a figure's endpoint handles off the scene WITHOUT deleting them (they
 * belong to the StickGraphicsItem and are re-shown by AddHandles()). Called before a
 * frame switch or a structural edit (MoveToFrame(), SplitStickFigure(), JOIN) so stale
 * handles don't linger on the canvas.
 */
void MyView::RemoveHandles(StickFigure *S)
{

    for(StickData*s:S->stick_list)
    {
        if(!s->view) continue;
        // a handle may be off the scene already (SceneRemover() on an undo restore, or a view
        // PopulateLiveFrame() attached without handles): removeItem() would only warn
        for(QGraphicsEllipseItem *handle : s->view->stick_handle)
            if(handle->scene() == scene())
                scene()->removeItem(handle);
    }
}
// clears the undo/redo history, to be called when a new file is loaded
/**
 * @details QUndoStack::clear() deletes every remaining FrameUndoCommand (each
 * frees its own before_/after_ FrameData in its destructor) — the old manual
 * per-entry delete loop and the clearUndoFlag choreography around it are both gone.
 */
void MyView::ClearUndo(){
    undo_stack->clear();
}
/**
 * @details Temporary stick view objects are built from the StickData, rendered on a throwaway
 * scene, then freed by that scene's destructor (the data outlives it: it is the caller's).
 * This mirrors StickFigure::UpdateIcon() for data with no live view: library entries and the
 * Variations tab's previews.
 */
QIcon RenderSticksIcon(const QList<StickData*> &sticks, const QRectF &source){
    QGraphicsScene icon_scene;
    QPixmap icon_pixmap(50,50);
    icon_pixmap.fill(Qt::white);
    icon_scene.setBackgroundBrush(QBrush(QColor(Qt::white)));
    for(StickData *stick_data : sticks){
        // the caller's sticks have no other view and never will (see the header), so wrapping
        // them directly (without cloning them) steals the back-pointer from no one
        StickGraphicsItem *render_view = new StickGraphicsItem(stick_data);
        render_view->setZValue(stick_data->z);
        render_view->br = render_view->UpdateBr(0);
        icon_scene.addItem(render_view); // the scene becomes the view's owner
    }
    if(source.isEmpty())
        icon_scene.setSceneRect(icon_scene.itemsBoundingRect().adjusted(-4, -4, 4, 4));
    else
        icon_scene.setSceneRect(source);
    QPainter painter(&icon_pixmap);
    icon_scene.render(&painter); // keeps the aspect ratio
    painter.end();
    return QIcon(icon_pixmap);
}
/**
 * @details Straight file write of the library data — the libFlag that used to select
 * the "library" behavior inside the shared operators is gone; FrameData's operator<<
 * has exactly one behavior.
 */
void MyView::SaveLibrary(QString file_name){
    // a library refused for being too new does NOT have its content in the buffer (which is
    // the previous library's): "Save current library" writes to the selected row's
    // file, so without this check it would destroy the only copy
    if(refused_library_files.contains(QFileInfo(file_name).absoluteFilePath())){
        QMessageBox::warning(this, tr("Library not saved"),
                             tr("\"%1\" was saved by a newer version of SAM and could not be "
                                "opened, so it will not be overwritten. Save to a different file "
                                "name instead.").arg(QFileInfo(file_name).fileName()));
        return;
    }
    QFile file(file_name);
    if(!file.open(QIODevice::WriteOnly)){
        return;
    }
    QDataStream out(&file);
    out << *stick_library_buffer;
    file.close();
}
/**
 * @details Builds a throwaway one-figure FrameData (the same record type a *.samlib file
 * holds) and writes it out — the currently-open library buffer (stick_library_buffer) is
 * never touched, so this can't disturb whatever the Libraries tab has loaded.
 */
void MyView::SaveStickFigureAsLibrary(const QString &file_name, StickFigure *figure){
    if(!figure || figure->stick_list.isEmpty())
        return;
    QFile file(file_name);
    if(!file.open(QIODevice::WriteOnly)){
        return;
    }
    FrameData single_figure_lib;
    single_figure_lib.stick_figures.append(ExtractStickFigureData(*figure));
    QDataStream out(&file);
    out << single_figure_lib;
    file.close();
}
/**
 * @details One prompt per load, not per stick: StickData::operator>> has already applied
 * the Arial fallback to every TEXT stick whose font is missing and collected the family
 * names, so this only reports and resets. Called by every load path (see myview.h).
 *
 * It also releases the load-time image pool, for the same reason and at the same moment:
 * both are state that operator>> accumulates across a whole file and that only a load's
 * end can know is complete. Necessarily BEFORE the early return below — the pool has to be
 * dropped after every load, not only after one that happened to hit a missing font.
 */
void MyView::ReportMissingTextFonts()
{
    ClearStickImagePool();
    if(missing_text_fonts.isEmpty())
        return;
    QMessageBox::warning(this, tr("Missing fonts"),
                         tr("These fonts of the imported text sticks are not installed on "
                            "this system and were replaced with Arial:\n\n%1")
                         .arg(missing_text_fonts.join(", ")));
    missing_text_fonts.clear();
}
/**
 * @details The pool and font list are dropped BEFORE the early return, for the same reason
 * ReportMissingTextFonts() drops the pool before its own: they must go after every load, not only
 * after one that happened to leave a message.
 */
void MyView::ReportRejectedFile(const QString &file_name)
{
    ClearStickImagePool();
    missing_text_fonts.clear();
    if(file_load_error.isEmpty())
        return;
    QMessageBox::critical(this, tr("Cannot open file"),
                          tr("\"%1\" was not opened.\n\n%2")
                          .arg(QFileInfo(file_name).fileName(), file_load_error));
    file_load_error.clear();
}
/**
 * @details The library buffer owns plain data: replacing it is delete + new, no
 * per-figure cleanup choreography (freeLibraryFrame is gone).
 */
void MyView::ClearCurrentLib(){
    my_current_library_widget->clear();
    delete stick_library_buffer;
    stick_library_buffer = new FrameData();
}
/**
 * @details Reads the library file into a NEW buffer first and only swaps it in once nothing was
 * refused, so a library saved by a newer version leaves the open one (buffer and list widget)
 * untouched; then builds the list-widget entries: each item stores its StickFigureData pointer
 * and an icon rendered from the data. mode!=0 keeps the widget untouched (legacy semantics,
 * currently unused).
 */
bool MyView::LoadLibrary(QString file_name, int mode){
    QFile file(file_name);
    if(!file.open(QIODevice::ReadOnly)){
        return false;
    }
    file_load_error.clear();
    FrameData *parsed = new FrameData();
    {
        QDataStream in(&file);
        in >> *parsed;
    }
    file.close();
    const QString library_path = QFileInfo(file_name).absoluteFilePath();
    if(!file_load_error.isEmpty()){
        delete parsed;
        refused_library_files.insert(library_path);
        ReportRejectedFile(file_name);
        return false;
    }
    refused_library_files.remove(library_path);
    my_current_library_widget->clear();
    delete stick_library_buffer;
    stick_library_buffer = parsed;
    ReportMissingTextFonts();
    if(mode)
        return true;
    // add all the library's stickfigures to the widget list
    for(StickFigureData *figure_data:stick_library_buffer->stick_figures){
        QListWidgetItem * added_item = new QListWidgetItem();
        added_item->setData(Qt::UserRole,QVariant::fromValue(figure_data));
        added_item->setData(Qt::DisplayRole,figure_data->name);
        added_item->setIcon(RenderSticksIcon(figure_data->stick_list, my_rect->rect()));
        my_current_library_widget->addItem(added_item);
    }
    return true;
}
/// @brief Cuts the FREEHAND sticks of a library entry to their own pixels: a figure added during a
///        draw session would otherwise keep whole session canvases in the library (the copy only;
///        the live figure and its session are untouched).
static void CropLibraryFreehands(StickFigureData *figure_data)
{
    for(StickData *stick : figure_data->stick_list)
        if(stick->stick_type == StickData::FREEHAND)
            stick->CropFreehandLayers();
}

/**
 * @details Extracts the current figure into a data record, appends it to the library
 * buffer and creates its widget entry (insert-after-current + select, as before). A draw
 * session is flushed first (FlushDrawSession()), so the entry has the current drawing.
 * @return the live source figure, or nullptr if it has no sticks.
 */
StickFigure* MyView::AddStickFigureToLibrary(const QString &name){
    FlushDrawSession();
    // with a multi-selection every selected figure goes into the library — the only
    // export allowed for a multi-selection (spec); the selection stays active
    if(MultiSelectionActive()){
        StickFigure *last_added = nullptr;
        QList<StickFigure*> selection = multi_selection;
        for(StickFigure *S : selection){
            if(S->stick_list.isEmpty())
                continue;
            StickFigureData *figure_data = ExtractStickFigureData(*S);
            CropLibraryFreehands(figure_data);
            stick_library_buffer->stick_figures.append(figure_data);
            QListWidgetItem *added_item = new QListWidgetItem();
            added_item->setData(Qt::UserRole,QVariant::fromValue(figure_data));
            added_item->setData(Qt::DisplayRole,figure_data->name);
            added_item->setIcon(RenderSticksIcon(figure_data->stick_list, my_rect->rect()));
            my_current_library_widget->addItem(added_item);
            last_added = S;
        }
        return last_added;
    }
    if(my_animation->CurrentFrame()->CurrentStickFigure() == nullptr) // possible after an undo/redo restore
        return nullptr;
    if(my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()>0)
    {
        StickFigureData *figure_data = ExtractStickFigureData(*my_animation->CurrentFrame()->CurrentStickFigure());
        CropLibraryFreehands(figure_data);
        if(!name.isEmpty())
            figure_data->name = name;
        stick_library_buffer->stick_figures.append(figure_data);
        QListWidgetItem * added_item = new QListWidgetItem();
        added_item->setData(Qt::UserRole,QVariant::fromValue(figure_data));
        added_item->setData(Qt::DisplayRole,figure_data->name);
        added_item->setIcon(RenderSticksIcon(figure_data->stick_list, my_rect->rect()));
        int new_idx = my_current_library_widget->currentRow()+1;
        my_current_library_widget->insertItem(new_idx,added_item);
        my_current_library_widget->clearSelection();
        added_item->setSelected(true);
        my_current_library_widget->setCurrentRow(new_idx);
        return my_animation->CurrentFrame()->CurrentStickFigure();
    }else
    {
        return nullptr;
    }

}
/**
 * @details Removes the selected entry from both the widget and the data buffer; the
 * record is freed with a plain delete (it owns its sticks, nothing else to detach).
 */
void MyView::RemoveFromLibrary(){
    // get selected item
    int idx = my_current_library_widget->currentRow();
    if(idx<0 || idx>=my_current_library_widget->count()) // nothing selected: without this, takeItem(-1) returns nullptr and crashes below
        return;
    QListWidgetItem *item_to_remove = my_current_library_widget->takeItem(idx);
    StickFigureData* to_remove = qvariant_cast<StickFigureData*>(item_to_remove->data(Qt::UserRole));
    delete item_to_remove;
    stick_library_buffer->stick_figures.removeAll(to_remove);
    delete to_remove;
}
/**
 * @brief Copies the "what it is painted with" half of one pen onto another.
 * @param target pen to modify; its width, cap and join style are left untouched.
 * @param source pen to copy the paint from.
 *
 * @details The paint of a pen is its whole QBrush, not just a colour: since the stroke
 * type combo box can make it a gradient or a tile, ATTRIBUTE_PENCOLOR cannot use
 * QPen::setColor() any more — that call REPLACES the brush with a flat one and would
 * silently drop the gradient it was asked to apply. Qt::NoPen ("no stroke") is a pen style
 * rather than a brush, so it is carried across separately, and leaving it restores a solid
 * line without disturbing any other line style.
 */
static void CopyPenPaint(QPen *target, const QPen &source)
{
    if(source.style() == Qt::NoPen){
        target->setStyle(Qt::NoPen);
        return;
    }
    if(target->style() == Qt::NoPen)
        target->setStyle(Qt::SolidLine);
    target->setBrush(source.brush());
}

/**
 * @details Copies one attribute (pen paint/width or brush, per `attribute`) from
 * my_pen/my_brush — the values the Style column's controls in widget.cpp keep in sync —
 * onto either the current stick (`all==false`) or every stick in the current figure
 * (`all==true`), refreshing the touched views and the figure icon. Snapshotted with
 * StoreUndo() first so the change is undoable.
 *
 * @note ATTRIBUTE_BRUSHCOLOR assigns the WHOLE brush (and ATTRIBUTE_PENCOLOR the whole pen
 * paint, through CopyPenPaint()), where both used to assign only a colour. That is what
 * makes the pattern/gradient/image fills applicable at all — a QBrush::setColor() call is
 * a documented no-op on a gradient or a texture brush. The visible consequence is that
 * applying a fill to a stick that had none now gives it one: "no fill" is the type combo's
 * None entry, not something the Apply buttons preserve.
 */
void MyView::SetGraphics(bool all, int attribute){
    // guards before StoreUndo, so an empty click (no current figure/stick,
    // possible after an undo/redo restore) doesn't leave a snapshot with no change on the stack
    if(my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(!all && my_animation->CurrentFrame()->CurrentStick() == nullptr)
        return;
    StoreUndo(CMD_SIMPLE);
    // with a multi-selection active the "global" (all) changes apply to
    // ALL the selected figures, without breaking the selection (spec)
    if(all && MultiSelectionActive()){
        for(StickFigure *S : multi_selection){
            for(StickData *s : S->stick_list)
                ApplyStyleToStick(s, attribute, true);
            S->UpdateIcon();
        }
        my_animation->current_frame->UpdateIcon();  // see the notes at the end of this method
        my_animation->UpdateStyleControls();
        return;
    }
    if(!all)
        ApplyStyleToStick(my_animation->CurrentFrame()->CurrentStick(), attribute, false);
    else{
        for(StickData * s:my_animation->CurrentFrame()->CurrentStickFigure()->stick_list)
            ApplyStyleToStick(s, attribute, true);
    }

    my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
    // ...and the FRAME's thumbnail, which StickFigure::UpdateIcon() doesn't touch: without this the
    // frame strip keeps showing the PREVIOUS fill until something is dragged
    // on the canvas (mouseReleaseEvent redraws it). It applies to every Apply, not just to
    // fills: a colour or thickness change left the same old thumbnail.
    my_animation->current_frame->UpdateIcon();
    // the stick's fill/stroke type may have just changed (a solid colour
    // turned into a gradient or texture) without the SELECTION having changed, and UpdateSliders() runs
    // only on selection: the checkboxes and sliders that depend on what the stick is painted with
    // must be re-evaluated here, or they stay as they were for the previous fill
    my_animation->UpdateStyleControls();
    emit VectorShapesChanged(); // a vector stick's layer thumbnails show the new paint
}

/// @details The stick's own fields always take the paint (a VECTOR stick draws its skeleton with
/// them while it has no shape); a VECTOR stick's shapes take it too, being what it really paints:
/// the current shape for a single-stick Apply, every shape for an "all" one.
void MyView::ApplyStyleToStick(StickData *s, int attribute, bool all_shapes)
{
    // one flag for pen and brush: the one that is NOT replaced below must not turn with it
    if(attribute == ATTRIBUTE_PENCOLOR || attribute == ATTRIBUTE_BRUSHCOLOR)
        StickGraphicsItem::SetPaintFollows(s, s->Paint(-1), my_brush_follows_stick);
    if(attribute == ATTRIBUTE_PENCOLOR){
        CopyPenPaint(&s->pen, my_pen);
        s->stroke_brush = my_stroke_brush;
    }
    else if(attribute == ATTRIBUTE_PENWIDTH)
        s->pen.setWidth(my_pen.width());
    else if(attribute == ATTRIBUTE_BRUSHCOLOR){
        s->brush = my_brush;
        s->texture_tiled = my_texture_tiled;
    }
    if(s->stick_type == StickData::VECTOR){
        if(all_shapes){
            for(int i = 0; i < s->vector_shapes.size(); i++)
                ApplyStyleToShape(s, i, attribute);
        }
        else if(my_animation->CurrentVectorShape(s) >= 0)
            ApplyStyleToShape(s, my_animation->CurrentVectorShape(s), attribute);
    }
    if(s->view)
        s->view->Refresh(0);
}
/**
 * @details Breaks the current figure at the selected stick: that stick and its subtree
 * are moved into a brand-new "_split" figure layer, the rest stays behind. Refuses to
 * split at the master (a figure can't lose its root). The tree surgery is done by
 * SplitStickFigures() (StickFigure.cpp); this method handles the surrounding view state
 * — remove/re-add handles, move the split-off sticks between the two figures'
 * total_sticks z-order entries, and select the new branch. Snapshotted with StoreUndo().
 */
void MyView::SplitStickFigure(){
    if(my_animation->CurrentFrame()->CurrentStickFigure()== nullptr || my_animation->CurrentFrame()->CurrentStick() == nullptr)
    {
        QMessageBox::about(this,"error","No stick item selected");
        return;
    }
    if(my_animation->CurrentFrame()->CurrentStick() == my_animation->CurrentFrame()->CurrentStickFigure()->master_stick)
    {
        QMessageBox::about(this,"error","cannot split a stickfigure from his master node");
        return;
    }
    StoreUndo();
    split_to_stick_figure = my_animation->CurrentFrame()->CurrentStickFigure();
    RemoveHandles(split_to_stick_figure);
    split_to_stick = split_to_stick_figure->current_stick;
    QList<StickData*> old_stick_list = my_animation->CurrentFrame()->CurrentStickFigure()->stick_list;

    StickFigure * branch = my_animation->current_frame->AddStickFigure(my_stick_figure_widget_list, split_to_stick_figure->name+"_split");
    SplitStickFigures(split_to_stick_figure,split_to_stick,branch);
    split_to_stick_figure->Refresh(0);
    // update the total list
    QList<StickData*> survivor_list = split_to_stick_figure->stick_list;
    for(StickData*s:old_stick_list){
        if(!survivor_list.contains(s)){
            my_animation->CurrentFrame()->total_sticks.removeAll(s);
        }
    }
    my_animation->CurrentFrame()->total_sticks.append(branch->stick_list);
    AddHandles(split_to_stick_figure);
    AddHandles(branch);
    //
    branch->Refresh(0);
    my_animation->CurrentFrame()->CurrentStickFigure() = branch;
    my_animation->CurrentFrame()->CurrentStick() = branch->stick_list[0];
    my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();

}

/// @details Membership in stick_list is the check that matters: during a 2-click draw the
/// half-drawn stick is already current, and grafting under it would break the tree once
/// EndDrawing() links it in.
StickData *MyView::SingleSelectedStick() const
{
    Frame *frame = my_animation->current_frame;
    if(frame == nullptr || MultiSelectionActive())
        return nullptr;
    StickFigure *figure = frame->CurrentStickFigure();
    if(figure == nullptr || !figure->stick_list.contains(figure->current_stick))
        return nullptr;
    return figure->current_stick;
}

/// @details Draw mode is closed first: a FREEHAND mid-session holds its canvas, not its image.
QString MyView::CopyStickBranch()
{
    ExitDrawMode();
    StickData *stick = SingleSelectedStick();
    if(stick == nullptr)
        return tr("Select a single stick to copy: the copy takes it and every stick hanging from it.");
    delete stick_copy_buffer; // the latest copy replaces the previous one
    stick_copy_buffer = ExtractStickBranch(stick);
    return QString();
}

/// @details The model work is GraftStickBranch() (StickFigure.cpp); this adds the view state
/// around it, as on_splitStick_clicked() does around Chop(): handles, the frame's z-order
/// list, the two thumbnails and the selection. With no stick selected, an empty current figure
/// takes the paste whole, its root becoming the master. Not mid-draw: the first stick of a figure
/// is already its master while being drawn, though stick_list is still empty.
QString MyView::PasteStickBranch(bool at_origin)
{
    ExitDrawMode();
    if(stick_copy_buffer == nullptr)
        return tr("No sticks have been copied yet.");
    StickData *stick = SingleSelectedStick();
    Frame *frame = my_animation->current_frame;
    StickFigure *figure = frame != nullptr ? frame->CurrentStickFigure() : nullptr;
    const bool into_empty = stick == nullptr && !MultiSelectionActive() && figure != nullptr
            && figure->stick_list.isEmpty() && figure->draw_count == 0;
    if(stick == nullptr && !into_empty)
        return tr("Select the single stick to paste the copied sticks at, or an empty layer.");
    StoreUndo();
    RemoveHandles(figure);
    QList<StickData*> pasted = GraftStickBranch(figure, stick, *stick_copy_buffer, at_origin);
    AddHandles(figure);
    frame->total_sticks.append(pasted);
    figure->UpdateIcon();
    frame->UpdateIcon();
    my_animation->UpdateTab(pasted.first()->stick_type);
    my_animation->UpdateSelection(pasted.first());
    RefreshSelectionForCurrentLayer();
    return QString();
}
/**
 * @details Applies a new canvas size to the scene: repaints the page rect (my_rect) and
 * limit rect at the new W/H, then — depending on `option` —
 * recentres every figure of every frame (REPO), recentres and rescales them (REPOSCALE,
 * via ScaleFrame()), or leaves them where they are (NOREPO). Called from
 * MyMainWindow::GetAnimationParams() after the options dialog changes the dimensions.
 */
void MyView::SizeChange(int option){

    QRectF old_rect = my_rect->rect();
    QPointF old_center = my_rect->rect().center();
    float amount =  W/my_rect->rect().width();
    my_rect->setPen(Qt::NoPen);
    my_rect->setBrush(QBrush(QColor(Qt::white)));
    scene()->setBackgroundBrush(QBrush(QColor(Qt::white)));
    my_rect->setRect(0,0,W,H);
    QPointF new_center = my_rect->rect().center();
    limit_rect->setRect(-my_rect->rect().width()/10, -my_rect->rect().height()/10, my_rect->rect().width()*1.1, my_rect->rect().height()*1.1);
    scene()->setSceneRect(limit_rect->rect());
    float dx = new_center.x()-old_center.x();
    float dy = new_center.y()-old_center.y();
    switch(option)
    {

        case REPOSCALE:
        {
            for(Frame*F:my_animation->frame_list){
                MarkFrameEdited(F); // edits frames that are not current
                ScaleFrame(F,amount,old_rect);
                for(StickFigure* S: F->stick_figures){
                    S->Traslate(dx,dy);
                }

            }
            break;
        }
        case REPO:
        {
            for(Frame*F:my_animation->frame_list){
                MarkFrameEdited(F); // edits frames that are not current
                for(StickFigure* S: F->stick_figures){
                    S->Traslate(dx,dy);
                }
            }
            break;
        }
        case NOREPO:
            break;
    }

}
/**
 * @details Shows the pixmap rendered for frame `idx` (ImageExport in PREVIEW mode, turned
 * into pixmaps by MySleeper::StartPlaying()), removing the
 * previous frame's pixmap first so they don't pile up on the scene during playback (the
 * whole preview_list is freed together only when playback ends).
 */
void MyView::DisplayPreview(int idx){
    // remove the previous frame's pixmap: otherwise one per frame piles up for the whole
    // playback, instead of being cleaned up only (all together) when playback ends
    if(idx>0)
        scene()->removeItem(preview_list[idx-1]);
    QGraphicsPixmapItem* render_img = preview_list[idx];

    scene()->addItem(render_img);
    //item->setZValue(0);
}

// ---------------------------------------------------------------------------------------
// VECTOR sticks: vector draw mode, node editing, the shape layers and their clipboard.
// Like the POLYGON session, nothing here stores a StickData*: the stick is always
// VectorStick(), re-derived from CurrentStick(), so an undo, a delete or a frame switch in
// the middle of a gesture can never leave a dangling pointer behind.
// ---------------------------------------------------------------------------------------

/// @details Drops one shape from a node selection, shifting the entries of the shapes above it
/// down by one, so the selection keeps naming the same nodes after a removal.
static void DropShapeFromSelection(QSet<QPair<int,int>> &selection, int removed)
{
    QSet<QPair<int,int>> kept;
    for(const QPair<int,int> &key : selection){
        if(key.first < removed)
            kept.insert(key);
        else if(key.first > removed)
            kept.insert(qMakePair(key.first - 1, key.second));
    }
    selection = kept;
}

/// @details Puts every anchor of one shape into a node selection, or takes them all out.
static void SelectShapeNodes(QSet<QPair<int,int>> &selection, int shape, int count, bool select)
{
    for(int j = 0; j < count; j++){
        if(select)
            selection.insert(qMakePair(shape, j));
        else
            selection.remove(qMakePair(shape, j));
    }
}

/**
 * @brief The current stick if it is a finished VECTOR stick with a live view, else nullptr.
 * @details The vector tools store no StickData*; every handler re-derives the stick here, so an
 * undo, delete or frame switch mid-gesture yields nullptr instead of a dangling pointer. A stick
 * still between its two DRAWVECTOR clicks (draw_count != 0) does not count.
 */
StickData *MyView::VectorStick() const
{
    return CurrentToolStick(StickData::VECTOR);
}

/// @details The morph tools' VectorStick(): same derivation, so they store no StickData* either.
StickData *MyView::MorphStick() const
{
    return CurrentToolStick(StickData::FREEHAND);
}

StickData *MyView::CurrentToolStick(int stick_type) const
{
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return nullptr;
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig == nullptr || fig->draw_count != 0)
        return nullptr; // a stick still being drawn (between its two clicks) has no shapes yet
    StickData *cs = my_animation->CurrentFrame()->CurrentStick();
    if(cs != nullptr && cs->stick_type == stick_type && cs->view)
        return cs;
    return nullptr;
}

/// @details Only one vector tool is active at a time, and only on a selected VECTOR stick:
/// asking for a tool with no such stick gives VT_NONE. Leaving the pen finishes the shape
/// being drawn; any change drops a gesture in progress.
void MyView::SetVectorTool(int vector_tool_id)
{
    if(vector_tool_id != VT_NONE && (IsMorphTool(vector_tool_id) ? MorphStick() : VectorStick()) == nullptr)
        vector_tool_id = VT_NONE;
    if(vector_tool == VT_PEN && vector_tool_id != VT_PEN)
        EndVectorShape();
    vec_gesture = VG_NONE;
    vec_lasso.clear();
    const bool changed = vector_tool != vector_tool_id;
    const bool morph_view = changed && (IsMorphTool(vector_tool) || IsMorphTool(vector_tool_id));
    vector_tool = vector_tool_id;
    if(morph_view)
        if(StickData *s = MorphStick())
            s->view->Refresh(0); // the rig overlay and the rest/posed view come and go with the tool
    if(viewport())
        viewport()->update(); // a lasso trace in the foreground goes with the gesture
    if(changed)
        emit VectorToolChanged(vector_tool);
}

/**
 * @brief Enters vector draw mode (the pen tool) on the current vector stick.
 * @details Called by the panel's pen button and by the 2nd click of DRAWVECTOR; just
 * SetVectorTool(VT_PEN), which falls back to VT_NONE when there is no vector stick.
 */
void MyView::EnterVectorMode()
{
    SetVectorTool(VT_PEN);
}

/**
 * @brief Leaves whatever vector tool is active; no-op when none is.
 * @details Reached from Esc/Enter/double click, every tool switch (ChangeTool()) and
 * ExitDrawMode(), so callers need not check vector_tool first.
 */
void MyView::ExitVectorMode()
{
    if(vector_tool != VT_NONE)
        SetVectorTool(VT_NONE);
}

/// @details A shape with a single anchor draws nothing, so it is removed here. That is not an
/// undo step of its own: the press that placed the anchor already took one, and undoing it
/// brings back the state before the anchor, which is the same picture.
void MyView::EndVectorShape()
{
    const int idx = vec_drawing_shape;
    vec_drawing_shape = -1;
    StickData *s = VectorStick();
    if(s == nullptr)
        return;
    s->view->vector_active_shape = -1;
    s->view->vector_preview_active = false;
    if(idx >= 0 && idx < s->vector_shapes.size() && s->vector_shapes[idx].nodes.size() < 2){
        RemoveVectorShape(s->vector_shapes, idx);
        DropShapeFromSelection(s->view->selected_vector_nodes, idx);
        if(my_animation->vector_shape_row >= s->vector_shapes.size())
            my_animation->vector_shape_row = s->vector_shapes.size() - 1;
    }
    VectorEdited(s);
}

/// @details The common tail of every edit of the current stick's content (vector shapes, morph rig):
/// repaint the stick, refresh the layer and frame thumbnails.
void MyView::StickEdited(StickData *stick)
{
    stick->view->Refresh(0);
    StickFigure *fig = my_animation->CurrentFrame()->CurrentStickFigure();
    if(fig != nullptr){
        fig->UpdateIcon();
        if(fig->linked_item)
            fig->linked_item->setIcon(*fig->stick_figure_icon);
    }
    my_animation->current_frame->UpdateIcon();
}

/// @details StickEdited(), then the vector panel is told its rows may have changed.
void MyView::VectorEdited(StickData *stick)
{
    StickEdited(stick);
    if(vector_tool == VT_TRANSFORM && viewport())
        viewport()->update(); // the Transform box is drawn in the foreground, outside the stick's rect
    emit VectorShapesChanged();
}

/**
 * @brief Clears the anchor selection of every vector stick in the current frame.
 * @details The selection lives on each stick's view (selected_vector_nodes), not on the model,
 * so it has to be dropped per stick whenever the selection context changes.
 */
void MyView::ClearVectorSelections()
{
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks){
        if(s->stick_type == StickData::VECTOR && s->view && !s->view->selected_vector_nodes.isEmpty()){
            s->view->selected_vector_nodes.clear();
            s->view->Refresh(0);
        }
    }
}

/// @details Every vector gesture starts here, ahead of the tool switch: the vector tools own every
/// left click (the right button ends an open shape in pen mode), and Ctrl+click edits nodes and
/// handles both in a vector tool and on the selection tools. A consumed press clears is_pressed,
/// so no tool drag in mouseMoveEvent() can start from it.
bool MyView::VectorMousePress(QMouseEvent *event)
{
    if(IsMorphTool(vector_tool))
        return MorphMousePress(event);
    const bool edit_points = IsHeld(HK_EDIT_POINTS, event->modifiers());
    const bool select_tool = tool == NOTOOL || tool == CLAMP || tool == DISPLACE;
    if(vector_tool == VT_NONE && !(edit_points && select_tool))
        return false;
    StickData *s = VectorStick();
    if(s == nullptr){
        ExitVectorMode(); // the stick went away under the tool (undo, delete, another selection)
        return false;
    }
    if(event->button() == Qt::RightButton){
        if(vector_tool != VT_PEN)
            return false;
        EndVectorShape(); // right click: the open shape ends, the next click starts a new one
        is_right_pressed = false;
        return true;
    }
    if(event->button() != Qt::LeftButton)
        return false;
    vec_press_pos = event->pos();
    vec_last = coord;
    vec_undo_taken = false;
    if(vector_tool == VT_TRANSFORM && viewport())
        viewport()->update(); // any press may change the selection the foreground box is drawn around
    if(edit_points){
        if(!VectorEditPress(s, event->modifiers())){
            // Ctrl+click on no node: the node selection lapses (Shift and Alt keep it)
            if(!IsHeld(HK_ADD, event->modifiers()) && !IsHeld(HK_REMOVE, event->modifiers())
                    && !s->view->selected_vector_nodes.isEmpty()){
                s->view->selected_vector_nodes.clear();
                s->view->Refresh(0);
            }
            if(vector_tool == VT_NONE)
                return false; // the selection tool's own Ctrl+click (pivot, vertices) carries on
        }
        is_pressed = false;
        return true;
    }
    is_pressed = false;
    switch(vector_tool){
    case VT_PEN:
        VectorPenPress(s);
        break;
    case VT_MAGNET:
        // every move of the drag re-applies the whole drag to the shapes as the press found them
        // (VectorMagnetStep()); the undo snapshot waits for the first anchor that moves
        vec_gesture = VG_MAGNET;
        vec_needs_undo = true;
        vec_press_scene = coord;
        vec_shapes0 = s->vector_shapes;
        break;
    case VT_SMUDGE:
        // every move of the drag is a step (VectorMouseMove()); the undo snapshot waits for the
        // first anchor that moves
        vec_gesture = VG_SMUDGE;
        vec_needs_undo = true;
        break;
    case VT_LASSO:
    case VT_RECT_SELECT: // the same gesture; the move turns the trace into the box
        vec_gesture = VG_LASSO;
        vec_press_scene = coord;
        vec_lasso.clear();
        vec_lasso << coord;
        break;
    case VT_FILL:
    case VT_STROKE:
    case VT_FILL_STROKE:
        BucketVectorShape(coord, vector_tool != VT_STROKE, vector_tool != VT_FILL);
        break;
    case VT_TRANSFORM:
        VectorTransformPress(s, event->modifiers());
        break;
    case VT_RECT:
    case VT_ELLIPSE:
        // the shape is made at the drag threshold (one undo step); a plain click makes nothing
        vec_gesture = VG_SHAPE;
        vec_press_scene = coord;
        vec_edit_shape = -1;
        vec_needs_undo = true;
        break;
    }
    return true;
}

/**
 * @details The Transform tool works on the ANCHOR selection (selected_vector_nodes), so whatever
 * the lasso or a Ctrl+click picked before is what it transforms, and a "selected shape" is simply a
 * shape with every anchor selected. The press goes to the first of:
 * - a handle of the box (VG_SCALE/VG_ROTATE). It comes before the anchors, since a box corner
 *   often sits on one: Ctrl+click still picks that anchor alone.
 * - an anchor or a shown curve handle, by VectorEditPress()'s own rules (Shift toggles, a drag
 *   moves the selection);
 * - a shape: all its anchors become the selection, and Shift adds the shape or takes it out. A
 *   shape that already has selected anchors keeps the selection as it is, so that a drag moves
 *   it (several shapes, or a few anchors picked by the lasso); if only some of its anchors were
 *   selected, a release without a drag then takes the whole shape (vec_click_shape);
 * - empty canvas: a lasso (Shift adds), which as a plain click drops the selection.
 * As everywhere in the vector tools, the undo snapshot waits for the drag threshold.
 */
void MyView::VectorTransformPress(StickData *s, Qt::KeyboardModifiers modifiers)
{
    vec_click_shape = -1;
    const int handle = HitVectorTransformHandle(coord);
    if(handle >= 0){
        vec_gesture = handle == 8 ? VG_ROTATE : VG_SCALE;
        vec_box_handle = handle;
        vec_box0 = VectorSelectionBox();
        vec_press_scene = coord;
        vec_shapes0 = s->vector_shapes;
        vec_edit_shape = 0; // the gesture acts on the whole selection: name a shape that exists
        vec_edit_node = 0;
        vec_needs_undo = true;
        return;
    }
    if(!VectorEditPress(s, modifiers)){
        // after the box and the anchors, as on the selection tool; it stands over the shape itself
        if(modifiers == Qt::NoModifier && TextureArrowPress(coord))
            return;
        const int hit = ShapeAt(*s, coord, PolyPickRadius());
        if(hit < 0){
            vec_gesture = VG_LASSO;
            vec_lasso.clear();
            vec_lasso << coord;
        }
        else{
            QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;
            const int count = s->vector_shapes[hit].nodes.size();
            bool whole = true, any = false;
            for(int j = 0; j < count; j++){
                const bool picked = selection.contains(qMakePair(hit, j));
                whole = whole && picked;
                any = any || picked;
            }
            const bool shift = IsHeld(HK_ADD, modifiers);
            if(shift)
                SelectShapeNodes(selection, hit, count, !whole);
            else if(!any){
                selection.clear();
                SelectShapeNodes(selection, hit, count, true);
            }
            else if(!whole)
                vec_click_shape = hit;
            my_animation->vector_shape_row = hit;
            if(!(shift && whole)){ // Shift on a selected shape only took it out: nothing to drag
                vec_gesture = VG_MOVE;
                vec_edit_shape = hit;
                vec_edit_node = 0;
                vec_needs_undo = true;
            }
            s->view->Refresh(0);
            emit VectorShapesChanged(); // the panel follows the shape just picked
        }
    }
}

/// @details The knob first, as in the figure box. Unlike the figure box, the scale squares win
/// over whatever lies under them (see VectorTransformPress()).
int MyView::HitVectorTransformHandle(const QPointF &scene) const
{
    QPointF h[9];
    if(!VectorTransformHandles(h))
        return -1;
    const float radius = const_cast<MyView*>(this)->PolyPickRadius();
    for(int i : { 8, 0, 1, 2, 3, 4, 5, 6, 7 })
        if(QLineF(scene, h[i]).length() <= radius)
            return i;
    return -1;
}

/// @details Anchors alone would cut through a curve, so the bezier between two selected
/// neighbours counts too (QPainterPath::boundingRect() is the curve's exact extent, not its
/// control points'). A segment with only one end selected is left out: it is not transformed
/// rigidly, so no box could hold it.
QRectF MyView::VectorSelectionBox() const
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return QRectF();
    const QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;
    const QTransform to_scene = s->PolygonTransform();
    QRectF box;
    int anchors = 0;
    auto grow = [&box, &anchors](const QPointF &p){
        if(anchors == 0)
            box = QRectF(p, QSizeF(0, 0));
        else
            box.setCoords(qMin(box.left(), p.x()), qMin(box.top(), p.y()),
                          qMax(box.right(), p.x()), qMax(box.bottom(), p.y()));
        anchors++;
    };
    for(int i = 0; i < s->vector_shapes.size(); i++){
        const VectorShape &shape = s->vector_shapes[i];
        const int n = shape.nodes.size();
        for(int j = 0; j < n; j++){
            if(!selection.contains(qMakePair(i, j)))
                continue;
            const VectorNode &a = shape.nodes[j];
            grow(to_scene.map(a.pos));
            const int k = j + 1 < n ? j + 1 : (shape.closed ? 0 : -1);
            if(k < 0 || k == j || !selection.contains(qMakePair(i, k)))
                continue;
            const VectorNode &b = shape.nodes[k];
            if(a.out_handle.isNull() && b.in_handle.isNull())
                continue; // a straight segment stays between its two anchors
            QPainterPath curve(to_scene.map(a.pos));
            curve.cubicTo(to_scene.map(a.pos + a.out_handle), to_scene.map(b.pos + b.in_handle),
                          to_scene.map(b.pos));
            const QRectF bulge = curve.boundingRect();
            grow(bulge.topLeft());
            grow(bulge.bottomRight());
        }
    }
    return anchors >= 2 ? box : QRectF();
}

/**
 * @brief The Transform tool's nine box handles around VectorSelectionBox(), scene coordinates.
 * @details Same order as SelectionHandles() (0-3 corners, 4-7 sides, 8 the rotation knob), so
 * drawForeground() can draw it with DrawTransformHandles(). Returns false unless VT_TRANSFORM
 * is active and the box exists.
 */
bool MyView::VectorTransformHandles(QPointF out[9]) const
{
    if(vector_tool != VT_TRANSFORM)
        return false;
    const QRectF box = VectorSelectionBox();
    if(box.isNull())
        return false;
    BoxHandles(box, const_cast<MyView*>(this)->PolyPickRadius() * 3.0, out);
    return true;
}

/**
 * @details Scale: the handle opposite the grabbed one stays put and the grabbed one follows the
 * cursor (by the drag, so grabbing it off-centre does not jump). A side handle scales its own axis
 * only, and an axis the box has no extent on is left alone. Dragging past the fixed handle mirrors
 * the selection, as in any vector editor. Rotation is about the box centre, by the angle the cursor
 * swept around it: y points down, so atan2 grows clockwise on screen, which is QTransform::rotate()'s
 * sense (the DISPLACE knob's convention).
 */
QTransform MyView::VectorGestureTransform(const QPointF &scene, bool constrain) const
{
    if(vec_gesture == VG_ROTATE){
        const QPointF centre = vec_box0.center();
        const QPointF from = vec_press_scene - centre, to = scene - centre;
        qreal turned = std::remainder((atan2(to.y(), to.x()) - atan2(from.y(), from.x())) * 180.0 / M_PI, 360.0);
        if(constrain)
            turned = qRound(turned / 15.0) * 15.0;
        return QTransform::fromTranslate(-centre.x(), -centre.y()) * QTransform().rotate(turned)
                * QTransform::fromTranslate(centre.x(), centre.y());
    }
    static const int opposite[8] = { 2, 3, 0, 1, 6, 7, 4, 5 };
    QPointF h[9];
    BoxHandles(vec_box0, 0, h);
    const QPointF grabbed = h[vec_box_handle], fixed = h[opposite[vec_box_handle]];
    const QPointF target = grabbed + scene - vec_press_scene;
    const QPointF span = grabbed - fixed;
    const bool corner = vec_box_handle < 4;
    const bool along_x = (corner || vec_box_handle == 5 || vec_box_handle == 7) && qAbs(span.x()) > 1e-9;
    const bool along_y = (corner || vec_box_handle == 4 || vec_box_handle == 6) && qAbs(span.y()) > 1e-9;
    qreal sx = along_x ? (target.x() - fixed.x()) / span.x() : 1.0;
    qreal sy = along_y ? (target.y() - fixed.y()) / span.y() : 1.0;
    if(constrain && along_x && along_y)
        sx = sy = qAbs(sx) > qAbs(sy) ? sx : sy;
    return QTransform::fromTranslate(-fixed.x(), -fixed.y()) * QTransform::fromScale(sx, sy)
            * QTransform::fromTranslate(fixed.x(), fixed.y());
}

/// @details The gesture is expressed in the scene and the anchors live in the stick's frame, so the
/// map is conjugated through PolygonTransform(): exact under any Stick Transform. Each anchor is
/// rebuilt from its state at the press, never from the previous move.
void MyView::ApplyVectorTransform(StickData *s, const QTransform &scene_xf)
{
    const QTransform to_scene = s->PolygonTransform();
    const QTransform local = to_scene * scene_xf * to_scene.inverted();
    for(const QPair<int,int> &key : s->view->selected_vector_nodes){
        if(key.first >= s->vector_shapes.size() || key.first >= vec_shapes0.size())
            continue;
        if(key.second >= s->vector_shapes[key.first].nodes.size() || key.second >= vec_shapes0[key.first].nodes.size())
            continue;
        s->vector_shapes[key.first].nodes[key.second] = MapNode(vec_shapes0[key.first].nodes[key.second], local);
    }
}

/// @details One undo step per anchor, as for a MULTILINE vertex. The drag that may follow turns
/// the new anchor smooth and belongs to the same step (VG_PLACE takes no snapshot of its own).
void MyView::VectorPenPress(StickData *s)
{
    const QTransform to_scene = s->PolygonTransform();
    if(vec_drawing_shape >= s->vector_shapes.size())
        vec_drawing_shape = -1; // an undo took the shape away
    if(vec_drawing_shape < 0 && VectorPenStartOnShape(s))
        return;
    StoreUndo();
    VectorNode node;
    node.pos = to_scene.inverted().map(coord);
    if(vec_drawing_shape >= 0){
        VectorShape &shape = s->vector_shapes[vec_drawing_shape];
        if(shape.nodes.size() >= 2
                && QLineF(to_scene.map(shape.nodes[0].pos), coord).length() <= PolyPickRadius()){
            // a click on the first anchor closes the shape; a drag shapes that anchor's handles
            shape.closed = true;
            vec_edit_shape = vec_drawing_shape;
            vec_edit_node = 0;
            vec_close_on_release = true;
            vec_gesture = VG_PLACE;
            vec_needs_undo = true;
            s->view->Refresh(0);
            return;
        }
        shape.nodes << node;
    }
    else{
        VectorShape shape = NewVectorShape(s);
        shape.nodes << node;
        s->vector_shapes << shape; // a new shape goes on top
        vec_drawing_shape = s->vector_shapes.size() - 1;
        my_animation->vector_shape_row = vec_drawing_shape;
        emit VectorShapesChanged(); // a new row for the panel
    }
    vec_edit_shape = vec_drawing_shape;
    vec_edit_node = s->vector_shapes[vec_drawing_shape].nodes.size() - 1;
    vec_close_on_release = false;
    vec_gesture = VG_PLACE;
    vec_needs_undo = true;
    s->view->vector_active_shape = vec_drawing_shape;
    s->view->Refresh(0);
}

/// @details The paint is the Style column's, as the bucket would give it, so a new shape looks
/// like whatever the user has dialled in.
VectorShape MyView::NewVectorShape(const StickData *s) const
{
    VectorShape shape;
    shape.name = tr("Shape %1").arg(s->vector_shapes.size() + 1);
    shape.pen = my_pen;
    shape.brush = my_brush;
    shape.brush_follows_stick = my_brush_follows_stick;
    shape.texture_tiled = my_texture_tiled;
    shape.stroke_brush = my_stroke_brush;
    return shape;
}

/**
 * @details The anchors of a closed rectangle (corners) or ellipse filling @p box, clockwise on
 * screen from the top-left / the right end, mapped into the stick's frame through @p to_local.
 * The ellipse is the usual four-arc bezier: an anchor at each end of both axes, smooth, with
 * handles 0.5523 (4/3·(√2−1)) of the radius along the tangent.
 */
static QList<VectorNode> BoxShapeNodes(const QRectF &box, bool ellipse, const QTransform &to_local)
{
    QList<VectorNode> nodes;
    if(!ellipse){
        for(const QPointF &corner : { box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft() }){
            VectorNode node;
            node.pos = corner;
            nodes << MapNode(node, to_local);
        }
        return nodes;
    }
    const QPointF c = box.center();
    const qreal kx = 0.5523 * box.width() / 2, ky = 0.5523 * box.height() / 2;
    const QPointF ends[4] = { QPointF(box.right(), c.y()), QPointF(c.x(), box.bottom()),
                              QPointF(box.left(), c.y()), QPointF(c.x(), box.top()) };
    const QPointF outs[4] = { QPointF(0, ky), QPointF(-kx, 0), QPointF(0, -ky), QPointF(kx, 0) };
    for(int i = 0; i < 4; i++){
        VectorNode node;
        node.pos = ends[i];
        node.out_handle = outs[i];
        node.in_handle = -outs[i];
        node.smooth = true;
        nodes << MapNode(node, to_local);
    }
    return nodes;
}

/// @details A point of the cubic p0..p3 at @p t (Bernstein form).
static QPointF CubicAt(const QPointF &p0, const QPointF &p1, const QPointF &p2, const QPointF &p3, qreal t)
{
    const qreal u = 1 - t;
    return u * u * u * p0 + 3 * u * u * t * p1 + 3 * u * t * t * p2 + t * t * t * p3;
}

/**
 * @details The first click of a pen shape (no shape being drawn) is checked against the shapes
 * already there:
 * - on an END anchor of a visible open shape: the pen draws on from there. A click on the first
 *   anchor reverses the shape first (one undo step; the picture does not change), so the pen
 *   always appends. A click on any other anchor starts a new shape, as before.
 * - on the outline of a selected shape (the current layer, or one with selected anchors): a new
 *   anchor is put on the curve there, one undo step, and becomes the selection. The segment is
 *   split with de Casteljau, so the outline keeps its exact path; a straight segment stays straight.
 *   A drag from the same press moves the new anchor (VG_MOVE) in that same undo step.
 * ponytail: the outline is hit by sampling each segment 32 times, so the new anchor lands within
 * 1/32 of a segment of the click; project onto the cubic if that ever shows.
 */
bool MyView::VectorPenStartOnShape(StickData *s)
{
    const QTransform to_scene = s->PolygonTransform();
    const float radius = PolyPickRadius();
    QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;

    int hit_shape = -1, hit_node = -1;
    qreal best = radius;
    for(int i = s->vector_shapes.size() - 1; i >= 0; i--){
        const VectorShape &shape = s->vector_shapes[i];
        if(!shape.visible)
            continue;
        for(int j = 0; j < shape.nodes.size(); j++){
            const qreal d = QLineF(to_scene.map(shape.nodes[j].pos), coord).length();
            if(d <= best){
                best = d;
                hit_shape = i;
                hit_node = j;
            }
        }
    }
    if(hit_shape >= 0){
        VectorShape &shape = s->vector_shapes[hit_shape];
        const int n = shape.nodes.size();
        if(shape.closed || (hit_node != 0 && hit_node != n - 1))
            return false; // not an end: a new shape starts on this anchor
        if(hit_node == 0 && n > 1){
            StoreUndo();
            std::reverse(shape.nodes.begin(), shape.nodes.end());
            for(VectorNode &node : shape.nodes)
                std::swap(node.in_handle, node.out_handle);
            QSet<QPair<int,int>> kept;
            for(const QPair<int,int> &key : selection)
                kept.insert(key.first == hit_shape ? qMakePair(key.first, n - 1 - key.second) : key);
            selection = kept;
        }
        vec_drawing_shape = hit_shape;
        my_animation->vector_shape_row = hit_shape;
        s->view->vector_active_shape = hit_shape;
        VectorEdited(s);
        return true;
    }

    const int current = my_animation->CurrentVectorShape(s);
    const int samples = 32;
    int seg_shape = -1, seg_node = -1;
    qreal seg_t = 0;
    best = radius;
    for(int i = s->vector_shapes.size() - 1; i >= 0; i--){
        const VectorShape &shape = s->vector_shapes[i];
        bool selected = i == current;
        for(const QPair<int,int> &key : selection)
            selected = selected || key.first == i;
        if(!shape.visible || !selected)
            continue;
        const int n = shape.nodes.size();
        const int segments = shape.closed ? n : n - 1;
        for(int j = 0; j < segments; j++){
            const VectorNode &a = shape.nodes[j], &b = shape.nodes[(j + 1) % n];
            for(int k = 1; k < samples; k++){
                const qreal t = k / qreal(samples);
                const QPointF p = to_scene.map(CubicAt(a.pos, a.pos + a.out_handle, b.pos + b.in_handle, b.pos, t));
                const qreal d = QLineF(p, coord).length();
                if(d < best){
                    best = d;
                    seg_shape = i;
                    seg_node = j;
                    seg_t = t;
                }
            }
        }
    }
    if(seg_shape < 0)
        return false;
    StoreUndo();
    VectorShape &shape = s->vector_shapes[seg_shape];
    VectorNode &a = shape.nodes[seg_node];
    VectorNode &b = shape.nodes[(seg_node + 1) % shape.nodes.size()];
    const QPointF p0 = a.pos, p1 = a.pos + a.out_handle, p2 = b.pos + b.in_handle, p3 = b.pos;
    VectorNode mid;
    mid.pos = CubicAt(p0, p1, p2, p3, seg_t);
    if(!a.out_handle.isNull() || !b.in_handle.isNull()){
        const qreal t = seg_t;
        const QPointF p01 = p0 + (p1 - p0) * t, p12 = p1 + (p2 - p1) * t, p23 = p2 + (p3 - p2) * t;
        const QPointF p012 = p01 + (p12 - p01) * t, p123 = p12 + (p23 - p12) * t;
        a.out_handle = p01 - p0;
        b.in_handle = p23 - p3;
        mid.in_handle = p012 - mid.pos;
        mid.out_handle = p123 - mid.pos;
        mid.smooth = true;
    }
    shape.nodes.insert(seg_node + 1, mid); // a's and b's references are not used past this line
    selection.clear();
    selection.insert(qMakePair(seg_shape, seg_node + 1));
    my_animation->vector_shape_row = seg_shape;
    VectorEdited(s);
    // a drag from this press moves the new anchor, inside the insertion's undo step
    vec_gesture = VG_MOVE;
    vec_edit_shape = seg_shape;
    vec_edit_node = seg_node + 1;
    vec_needs_undo = true;
    vec_undo_taken = true;
    return true;
}

/// @details Handles are tested first, since they are drawn above the anchors and only where they
/// are shown (selected anchors, and the shape being drawn); then the nearest anchor within the
/// pick radius. The undo snapshot waits for a real drag, so a plain click leaves no empty step.
bool MyView::VectorEditPress(StickData *s, Qt::KeyboardModifiers modifiers)
{
    const QTransform to_scene = s->PolygonTransform();
    const float radius = PolyPickRadius();
    QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;
    for(int i = s->vector_shapes.size() - 1; i >= 0; i--){
        const VectorShape &shape = s->vector_shapes[i];
        if(!shape.visible)
            continue;
        for(int j = 0; j < shape.nodes.size(); j++){
            if(!selection.contains(qMakePair(i, j)) && i != vec_drawing_shape)
                continue;
            const VectorNode &node = shape.nodes[j];
            for(int side = 0; side < 2; side++){
                const QPointF handle = side == 0 ? node.in_handle : node.out_handle;
                if(handle.isNull())
                    continue;
                if(QLineF(to_scene.map(node.pos + handle), coord).length() <= radius){
                    vec_gesture = VG_HANDLE;
                    vec_edit_shape = i;
                    vec_edit_node = j;
                    vec_edit_side = side;
                    vec_needs_undo = true;
                    return true;
                }
            }
        }
    }
    int best_shape = -1, best_node = -1;
    qreal best = radius;
    for(int i = s->vector_shapes.size() - 1; i >= 0; i--){
        const VectorShape &shape = s->vector_shapes[i];
        if(!shape.visible)
            continue;
        for(int j = 0; j < shape.nodes.size(); j++){
            const qreal d = QLineF(to_scene.map(shape.nodes[j].pos), coord).length();
            if(d <= best){
                best = d;
                best_shape = i;
                best_node = j;
            }
        }
    }
    if(best_shape < 0)
        return false;
    const QPair<int,int> key(best_shape, best_node);
    if(IsHeld(HK_REMOVE, modifiers)){
        // Alt takes the anchor out, the rest stays selected, and nothing moves (as Alt on figures)
        if(selection.remove(key))
            s->view->Refresh(0);
        return true;
    }
    if(IsHeld(HK_ADD, modifiers))
        selection.insert(key); // Shift adds, keeping the rest: a selected anchor stays selected
    else if(!selection.contains(key)){
        selection.clear(); // a click on an unselected anchor: single selection
        selection.insert(key);
    }
    // (a click on an anchor already selected keeps the set, so a multi-selection can be dragged)
    my_animation->vector_shape_row = best_shape;
    vec_gesture = VG_MOVE;
    vec_edit_shape = best_shape; // every gesture names its anchor: the move's range check reads it
    vec_edit_node = best_node;
    vec_needs_undo = true;
    s->view->Refresh(0);
    emit VectorShapesChanged(); // the panel follows the shape just picked
    return true;
}

/**
 * @brief The vector half of mouseMoveEvent(); true when it handled the move.
 * @details With a left-button gesture running it applies the drag (anchor placement, move, handle,
 * Transform box) after the drag threshold, taking the deferred StoreUndo() on the first real move.
 * Otherwise, in pen mode, it only moves the preview of the next segment.
 */
bool MyView::VectorMouseMove(QMouseEvent *event)
{
    if(vec_gesture == VG_MORPH)
        return MorphMouseMove(event);
    if(vec_gesture == VG_MAGNET){
        if(event->buttons() & Qt::LeftButton)
            VectorMagnetStep(coord);
        return true;
    }
    if(vec_gesture == VG_SMUDGE){
        if(event->buttons() & Qt::LeftButton)
            VectorSmudgeStep(vec_last, coord);
        vec_last = coord;
        return true;
    }
    StickData *s = VectorStick();
    if(vec_gesture != VG_NONE && (event->buttons() & Qt::LeftButton)){
        if(s == nullptr){
            vec_gesture = VG_NONE;
            return true;
        }
        if(vec_gesture == VG_LASSO){
            if(vector_tool == VT_RECT_SELECT) // a closed 5-point polygon: the release and the trace need nothing else
                vec_lasso = QPolygonF(QRectF(vec_press_scene, coord).normalized());
            else
                vec_lasso << coord;
            if(viewport())
                UpdateOverlay();
            return true;
        }
        if(vec_needs_undo){
            // below the drag threshold it is still a click
            if((event->pos() - vec_press_pos).manhattanLength() < QApplication::startDragDistance())
                return true;
            if(vec_gesture != VG_PLACE && !vec_undo_taken)
                StoreUndo(); // a placed or inserted anchor's press already took the step
            vec_needs_undo = false;
            if(vec_gesture == VG_SHAPE){
                VectorShape shape = NewVectorShape(s);
                shape.closed = true;
                s->vector_shapes << shape; // on top, like a pen shape
                vec_edit_shape = s->vector_shapes.size() - 1;
                my_animation->vector_shape_row = vec_edit_shape;
                emit VectorShapesChanged(); // a new row for the panel
            }
        }
        if(vec_edit_shape >= s->vector_shapes.size()){
            vec_gesture = VG_NONE;
            return true;
        }
        const QTransform to_local = s->PolygonTransform().inverted();
        if(vec_gesture == VG_PLACE){
            VectorNode &node = s->vector_shapes[vec_edit_shape].nodes[vec_edit_node];
            const QPointF drag = to_local.map(coord) - node.pos;
            node.out_handle = drag;
            node.in_handle = -drag;
            node.smooth = true;
        }
        else if(vec_gesture == VG_MOVE){
            const QPointF delta = to_local.map(coord) - to_local.map(vec_last);
            for(const QPair<int,int> &key : s->view->selected_vector_nodes)
                if(key.first < s->vector_shapes.size() && key.second < s->vector_shapes[key.first].nodes.size())
                    s->vector_shapes[key.first].nodes[key.second].pos += delta;
        }
        else if(vec_gesture == VG_HANDLE){
            VectorNode &node = s->vector_shapes[vec_edit_shape].nodes[vec_edit_node];
            const QPointF handle = to_local.map(coord) - node.pos;
            QPointF &dragged = vec_edit_side == 0 ? node.in_handle : node.out_handle;
            QPointF &other = vec_edit_side == 0 ? node.out_handle : node.in_handle;
            dragged = handle;
            if(IsHeld(HK_BREAK_CURVE, event->modifiers()))
                node.smooth = false; // Alt breaks the anchor into a corner
            else if(node.smooth){
                // the other handle stays on the same line, keeping its own length
                const qreal len = QLineF(QPointF(0, 0), handle).length();
                const qreal other_len = QLineF(QPointF(0, 0), other).length();
                if(len > 1e-9)
                    other = -handle * (other_len > 1e-9 ? other_len / len : 1.0);
            }
        }
        else if(vec_gesture == VG_SCALE || vec_gesture == VG_ROTATE)
            ApplyVectorTransform(s, VectorGestureTransform(coord, IsHeld(HK_SNAP, event->modifiers())));
        else if(vec_gesture == VG_SHAPE && vec_edit_shape >= 0)
            s->vector_shapes[vec_edit_shape].nodes = BoxShapeNodes(QRectF(vec_press_scene, coord).normalized(),
                                                                   vector_tool == VT_ELLIPSE, to_local);
        vec_last = coord;
        s->view->Refresh(1);
        if(vector_tool == VT_TRANSFORM && viewport())
            UpdateOverlay(); // the box is drawn in the foreground
        return true;
    }
    if(vector_tool == VT_PEN && s != nullptr){
        // the next segment follows the mouse
        if(vec_drawing_shape >= s->vector_shapes.size())
            vec_drawing_shape = -1;
        s->view->vector_active_shape = vec_drawing_shape;
        s->view->vector_preview_active = vec_drawing_shape >= 0;
        s->view->vector_preview_point = coord;
        s->view->Refresh(1);
        return true;
    }
    return false;
}

/**
 * @brief The vector half of mouseReleaseEvent(); true when it ended a vector gesture.
 * @details Ends the gesture: a lasso selects its anchors, a closing click finishes the shape, and
 * a press that never passed the drag threshold only picks (no undo step, no edit signal).
 */
bool MyView::VectorMouseRelease(QMouseEvent *event)
{
    if(vec_gesture == VG_MORPH)
        return MorphMouseRelease(event);
    if(event->button() != Qt::LeftButton || vec_gesture == VG_NONE)
        return false;
    const int gesture = vec_gesture;
    vec_gesture = VG_NONE;
    vec_shapes0.clear();
    if(vector_tool == VT_TRANSFORM && viewport())
        viewport()->update(); // the box settles on the selection as the gesture left it
    StickData *s = VectorStick();
    if(s == nullptr)
        return true;
    if(gesture == VG_LASSO){
        LassoSelectVectorNodes(vec_lasso, IsHeld(HK_ADD, event->modifiers()));
        vec_lasso.clear();
        if(viewport())
            viewport()->update();
        return true;
    }
    if(gesture == VG_PLACE && vec_close_on_release){
        vec_close_on_release = false;
        vec_drawing_shape = -1; // closed: the next click starts a new shape
        s->view->vector_active_shape = -1;
        s->view->vector_preview_active = false;
    }
    if(gesture == VG_MOVE && vec_needs_undo && vec_click_shape >= 0 && vec_click_shape < s->vector_shapes.size()){
        // the Transform tool, a click on a shape with only some anchors selected: the whole shape
        s->view->selected_vector_nodes.clear();
        SelectShapeNodes(s->view->selected_vector_nodes, vec_click_shape,
                         s->vector_shapes[vec_click_shape].nodes.size(), true);
    }
    vec_click_shape = -1;
    if(gesture == VG_PLACE || !vec_needs_undo)
        VectorEdited(s); // something changed
    else
        s->view->Refresh(0); // a click that only picked an anchor
    vec_needs_undo = false;
    return true;
}

/// @details Esc, Enter and the Delete key while a vector tool is active. Esc and Enter both leave
/// the tool (spec: they exit vector draw mode); Delete removes the selected anchors and, with
/// none selected, leaves the tool and lets the key delete the stick as usual.
bool MyView::VectorKeyPress(QKeyEvent *event)
{
    if(vector_tool == VT_NONE)
        return false;
    switch(ShortcutOf(event)){
    case SC_CANCEL:
    case SC_FINISH:
        ExitVectorMode();
        return true;
    case SC_DELETE:
        if(IsMorphTool(vector_tool) ? DeleteSelectedMorphVertex() : DeleteSelectedVectorNodes())
            return true;
        ExitVectorMode();
        return false;
    default:
        return false;
    }
}

// ===== Morph rig (FREEHAND) ===========================================================
// The tools ride the vector tools' modal plumbing (VectorMousePress/Move/Release/KeyPress dispatch
// here first). Gesture state is an index (vec_edit_node) and the selection an index on the view,
// both re-checked against MorphStick() on every event, so an undo, a delete or a selection change
// mid-gesture can never leave a dangling reference.

/// @details Nearest first, like StickFigure::SelectStick(); the radius is the vertex tools' pick radius.
int MyView::MorphVertexAt(StickData *s, const QPointF &scene, bool rest)
{
    const QTransform to_scene = s->view->FreehandGridToScene();
    qreal best = PolyPickRadius();
    int found = -1;
    for(int i = 0; i < s->morph_vertices.size(); i++){
        const MorphVertex &v = s->morph_vertices[i];
        const qreal d = QLineF(to_scene.map(rest ? v.rest : v.pos), scene).length();
        if(d <= best){
            best = d;
            found = i;
        }
    }
    return found;
}

void MyView::SelectMorphVertex(int index)
{
    StickData *s = MorphStick();
    if(s == nullptr)
        return;
    if(index < -1 || index >= s->morph_vertices.size())
        index = -1;
    s->view->morph_selected = index;
    morph_params_undo_taken = false;
    if(index >= 0){
        morph_weight = qRound(s->morph_vertices[index].weight * 100);
        morph_size = qRound(s->morph_vertices[index].size);
    }
    s->view->Refresh(0);
    emit MorphVerticesChanged();
}

/// @details A vertex under the press is picked and may be dragged (VG_MORPH; the add tool drags its
/// rest position like the edit tool). On empty canvas the add tool adds a vertex: a new root, or with
/// Ctrl a child of the selected one (a root when nothing is selected). Its rest position is the click on the
/// grid; its posed one is where its parent's bone takes that point, so on a posed frame it rides its
/// parent instead of being pulled apart. The others deselect.
bool MyView::MorphMousePress(QMouseEvent *event)
{
    StickData *s = MorphStick();
    if(s == nullptr){
        ExitVectorMode(); // the stick went away under the tool (undo, delete, another selection)
        return false;
    }
    if(event->button() != Qt::LeftButton)
        return false;
    is_pressed = false;
    morph_params_undo_taken = false; // a spin box edit after this press is a step of its own
    vec_press_pos = event->pos();
    vec_last = coord;
    const bool rest = vector_tool != VT_MORPH_MOVE;
    const int hit = MorphVertexAt(s, coord, rest);
    if(hit >= 0){
        SelectMorphVertex(hit);
        vec_gesture = VG_MORPH;
        vec_edit_node = hit;
        vec_needs_undo = true;
        return true;
    }
    if(vector_tool != VT_MORPH_ADD){
        SelectMorphVertex(-1);
        return true;
    }
    QList<MorphVertex> &rig = s->morph_vertices;
    const int selected = s->view->morph_selected;
    MorphVertex v;
    v.parent = IsHeld(HK_MORPH_CHAIN, event->modifiers()) && selected >= 0 && selected < rig.size() ? selected : -1;
    v.rest = s->view->FreehandGridToScene().inverted().map(coord);
    v.pos = v.parent >= 0 ? MorphBoneTransform(rig, v.parent).map(v.rest) : v.rest;
    v.weight = qBound(0, morph_weight, 100) / 100.0;
    v.size = qMax(0, morph_size);
    StoreUndo();
    rig << v;
    SelectMorphVertex(rig.size() - 1);
    MorphEdited(s);
    return true;
}

bool MyView::MorphMouseMove(QMouseEvent *event)
{
    StickData *s = MorphStick();
    if(!(event->buttons() & Qt::LeftButton) || s == nullptr
            || vec_edit_node < 0 || vec_edit_node >= s->morph_vertices.size()){
        vec_gesture = VG_NONE;
        return true;
    }
    if(vec_needs_undo){
        if((event->pos() - vec_press_pos).manhattanLength() < QApplication::startDragDistance())
            return true; // still a click
        StoreUndo(); // the drag's one snapshot, before its first change
        vec_needs_undo = false;
    }
    MoveMorphVertex(s->morph_vertices, vec_edit_node, s->view->FreehandGridToScene().inverted().map(coord),
                    IsHeld(HK_MORPH_CHAIN, event->modifiers()), vector_tool != VT_MORPH_MOVE);
    vec_last = coord;
    s->view->Refresh(1);
    return true;
}

bool MyView::MorphMouseRelease(QMouseEvent *event)
{
    if(event->button() != Qt::LeftButton)
        return false;
    vec_gesture = VG_NONE;
    StickData *s = MorphStick();
    if(s != nullptr && !vec_needs_undo)
        MorphEdited(s); // something moved: thumbnails and the panel follow
    vec_needs_undo = false;
    return true;
}

void MyView::MorphEdited(StickData *stick)
{
    StickEdited(stick);
    emit MorphVerticesChanged();
}

bool MyView::SetMorphVertexParams(int weight, int size)
{
    StickData *s = MorphStick();
    if(s == nullptr)
        return false;
    const int index = s->view->morph_selected;
    if(index < 0 || index >= s->morph_vertices.size())
        return false;
    const double new_weight = qBound(0, weight, 100) / 100.0;
    const double new_size = qMax(0, size);
    const MorphVertex &v = s->morph_vertices.at(index);
    if(v.weight == new_weight && v.size == new_size)
        return false;
    if(!morph_params_undo_taken){
        StoreUndo();
        morph_params_undo_taken = true;
    }
    MorphVertex &edited = s->morph_vertices[index]; // after StoreUndo(): this detaches from the snapshot sharing the list
    edited.weight = new_weight;
    edited.size = new_size;
    morph_weight = qBound(0, weight, 100);
    morph_size = qMax(0, size);
    MorphEdited(s);
    return true;
}

/// @details The binding is a property of the stick, like its rig: a frame snapshot carries it, so
/// undo puts the old one back, and the view's skin cache keys on it.
bool MyView::SetMorphBinding(MorphBinding binding)
{
    StickData *s = MorphStick();
    if(s == nullptr || s->morph_binding == binding)
        return false;
    StoreUndo();
    s->morph_binding = binding;
    MorphEdited(s);
    return true;
}

/// @details Steps:
/// 1. Warp a COPY of every layer with DeformImage(), the stick's binding and the rig as it is (rest
///    still differs from pos: the warp reads rest as its pose-free setup). Hidden and mask layers are
///    warped too, each one unmasked, so a mask moves with the layers it cuts. paint() instead warps a
///    layer already cut by its mask, so a masked layer matches the screen up to resampling and may
///    differ where the mesh folds.
/// 2. Refuse (no undo step, nothing changed) if any layer hit DeformImage()'s MORPH_MAX_SIDE fallback:
///    that layer would stay at rest while the rig's rest moves, so later poses would no longer fit it.
/// 3. One undo snapshot, then install the warped layers and set rest = pos (the rig is unposed).
/// 4. CropFreehandLayers(): a warped layer can sit outside the old grid (even at negative
///    coordinates), so the grid is re-fitted to the painted pixels; every pixel keeps its scene place
///    and the rig shifts with the grid.
/// Only this frame's live record changes: other frames and the stick's stored variations keep theirs.
bool MyView::ApplyMorphPose()
{
    StickData *s = MorphStick();
    if(s == nullptr || !MorphPosed(s->morph_vertices))
        return false;
    QList<FreehandLayer> warped = s->freehand_layers;
    for(FreehandLayer &layer : warped){
        QPoint origin;
        bool too_large = false;
        // a throwaway skin (nullptr): the bake runs once
        layer.image = DeformImage(layer.image, layer.origin, s->morph_vertices, &origin, nullptr,
                                  s->morph_binding, &too_large);
        if(too_large)
            return false;
        layer.origin = origin;
    }
    StoreUndo();
    s->freehand_layers = warped;
    for(MorphVertex &v : s->morph_vertices)
        v.rest = v.pos;
    s->CropFreehandLayers();
    MorphEdited(s);
    return true;
}

bool MyView::DeleteSelectedMorphVertex()
{
    StickData *s = MorphStick();
    if(s == nullptr)
        return false;
    const int index = s->view->morph_selected;
    if(index < 0 || index >= s->morph_vertices.size())
        return false;
    StoreUndo();
    RemoveMorphSubtree(s->morph_vertices, index);
    s->view->morph_selected = -1;
    MorphEdited(s);
    return true;
}

/**
 * @brief Selects the anchors of the visible shapes inside @p lasso (scene coordinates).
 * @details Finishes the VG_LASSO gesture of the Lasso and Transform tools; @p add (Shift) keeps
 * the existing selection. Hidden shapes are skipped so Delete cannot remove what nobody sees.
 */
void MyView::LassoSelectVectorNodes(const QPolygonF &lasso, bool add)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return;
    QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;
    if(!add)
        selection.clear();
    const QTransform to_scene = s->PolygonTransform();
    for(int i = 0; i < s->vector_shapes.size(); i++){
        const VectorShape &shape = s->vector_shapes[i];
        if(!shape.visible)
            continue;
        for(int j = 0; j < shape.nodes.size(); j++)
            if(lasso.containsPoint(to_scene.map(shape.nodes[j].pos), Qt::OddEvenFill))
                selection.insert(qMakePair(i, j));
    }
    s->view->Refresh(0);
}

/// @details Only the CURRENT shape (the layer picked in the panel) is moved, so a sweep never drags
/// the shapes around it. Handles are offsets, so they ride along unchanged. The radius is in screen
/// pixels, like the pick radius, so the reach looks the same at any zoom. Works in scene space through
/// PolygonTransform(), like the Transform tool. With core 0 the weight is the freehand magnet's
/// falloff (1 - (d/R)^2)^2 (MagnetDrag()).
bool MyView::MoveCurrentShapeNodes(const QPointF &centre, int radius_px, double core,
                                   const std::function<QPointF(const QPointF&, double)> &move)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return false;
    const int index = my_animation->CurrentVectorShape(s);
    if(index < 0 || index >= s->vector_shapes.size() || !s->vector_shapes[index].visible)
        return false;
    const double radius = QLineF(mapToScene(QPoint(0, 0)), mapToScene(QPoint(radius_px, 0))).length();
    if(radius <= 0)
        return false;
    core = qBound(0.0, core, 0.99);
    const QTransform to_scene = s->PolygonTransform();
    const QTransform to_local = to_scene.inverted();
    QList<QPair<int, QPointF>> moved; // anchor, its new local position
    const QList<VectorNode> &nodes = s->vector_shapes[index].nodes;
    for(int j = 0; j < nodes.size(); j++){
        const QPointF at = to_scene.map(nodes[j].pos);
        const double u = QLineF(at, centre).length() / radius;
        if(u >= 1.0)
            continue; // out of reach
        const QPointF to = move(at, CoreFalloff(u, core));
        if(to != at)
            moved << qMakePair(j, to_local.map(to));
    }
    if(moved.isEmpty())
        return false;
    if(vec_needs_undo){
        StoreUndo(); // the gesture's one snapshot, before its first change
        vec_needs_undo = false;
    }
    VectorShape &shape = s->vector_shapes[index];
    for(const QPair<int, QPointF> &m : moved)
        shape.nodes[m.first].pos = m.second;
    s->view->Refresh(1);
    return true;
}

/// @details The current shape's anchors go back to where the press found them, then each one within
/// the radius of the press moves by the whole drag times its weight (1 - (d/R)^2)^2: the anchor under
/// the press follows the cursor, the farther ones less, none past the radius. Nothing compounds from
/// step to step, so holding still changes nothing and the anchors never gather into a point.
bool MyView::VectorMagnetStep(const QPointF &scene)
{
    StickData *s = VectorStick();
    const int index = s ? my_animation->CurrentVectorShape(s) : -1;
    if(index < 0 || index >= s->vector_shapes.size() || index >= vec_shapes0.size())
        return false;
    s->vector_shapes[index].nodes = vec_shapes0[index].nodes; // unchanged until the first move: the undo snapshot is still right
    const QPointF drag = (scene - vec_press_scene) * (qBound(0, vector_magnet_strength, 100) / 100.0);
    if(MoveCurrentShapeNodes(vec_press_scene, vector_magnet_radius, 0.0,
                             [&](const QPointF &at, double weight){ return at + drag * weight; }))
        return true;
    if(!vec_needs_undo)
        s->view->Refresh(1); // back at the press: the anchors moved earlier are home again
    return false;
}

/// @details "Uses the brush": the freehand brush's size (its diameter, here in screen pixels),
/// hardness (the full-weight core) and opacity (the intensity: at 100% the anchors under the core
/// follow the cursor exactly). The weight is read around where the drag segment starts, so anchors
/// are pushed ahead of the brush. Every mouse move is one step; the drag is the gesture.
bool MyView::VectorSmudgeStep(const QPointF &from, const QPointF &to)
{
    const double intensity = qBound(0, draw_brush_opacity, 100) / 100.0;
    const QPointF drag = to - from;
    if(intensity == 0 || drag.isNull())
        return false;
    return MoveCurrentShapeNodes(from, qMax(1, draw_brush_size / 2), draw_brush_hardness / 100.0,
                                 [&](const QPointF &at, double weight){ return at + drag * (intensity * weight); });
}

/// @details One undo step for every selected anchor of every vector stick in the frame. A shape
/// left with fewer than two anchors draws nothing and goes as well.
bool MyView::DeleteSelectedVectorNodes()
{
    if(my_animation->current_frame == nullptr || my_animation->current_frame->stick_figures.isEmpty())
        return false;
    QList<StickData*> holders;
    for(StickData *s : my_animation->CurrentFrame()->total_sticks)
        if(s->stick_type == StickData::VECTOR && s->view && !s->view->selected_vector_nodes.isEmpty())
            holders << s;
    if(holders.isEmpty())
        return false;
    EndVectorShape(); // the shape being drawn is finished first, so no index moves under it
    StoreUndo();
    for(StickData *s : holders){
        QList<QPair<int,int>> picked = s->view->selected_vector_nodes.values();
        std::sort(picked.begin(), picked.end(), std::greater<QPair<int,int>>());
        for(const QPair<int,int> &key : picked)
            if(key.first < s->vector_shapes.size() && key.second < s->vector_shapes[key.first].nodes.size())
                s->vector_shapes[key.first].nodes.removeAt(key.second);
        s->view->selected_vector_nodes.clear();
        for(int i = s->vector_shapes.size() - 1; i >= 0; i--)
            if(s->vector_shapes[i].nodes.size() < 2)
                RemoveVectorShape(s->vector_shapes, i);
        if(my_animation->vector_shape_row >= s->vector_shapes.size())
            my_animation->vector_shape_row = s->vector_shapes.size() - 1;
        VectorEdited(s);
    }
    return true;
}

/// @details An anchor is curved when it has a handle. Curved handles are the Catmull-Rom tangent,
/// (next - prev) / 6 on each side, in stick-local space (an affine map keeps it the same curve);
/// an end of an open shape stands in for its missing neighbour and gets no handle on that side.
bool MyView::ToggleVectorNodeCurves()
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return false;
    QList<QPair<int,int>> picked;
    bool make_curved = false;
    for(const QPair<int,int> &key : s->view->selected_vector_nodes){
        if(key.first >= s->vector_shapes.size() || key.second >= s->vector_shapes[key.first].nodes.size())
            continue;
        const VectorNode &node = s->vector_shapes[key.first].nodes[key.second];
        make_curved = make_curved || (node.in_handle.isNull() && node.out_handle.isNull());
        picked << key;
    }
    if(picked.isEmpty())
        return false;
    StoreUndo();
    // the handles are worked out from the anchors alone, so the order the nodes change in does not matter
    for(const QPair<int,int> &key : picked){
        VectorShape &shape = s->vector_shapes[key.first];
        VectorNode &node = shape.nodes[key.second];
        node.in_handle = node.out_handle = QPointF();
        node.smooth = make_curved;
        if(!make_curved)
            continue;
        const int n = shape.nodes.size();
        const int prev = key.second > 0 ? key.second - 1 : (shape.closed ? n - 1 : -1);
        const int next = key.second + 1 < n ? key.second + 1 : (shape.closed ? 0 : -1);
        const QPointF tangent = ((next >= 0 ? shape.nodes[next].pos : node.pos)
                                 - (prev >= 0 ? shape.nodes[prev].pos : node.pos)) / 6.0;
        if(prev >= 0)
            node.in_handle = -tangent;
        if(next >= 0)
            node.out_handle = tangent;
    }
    VectorEdited(s);
    return true;
}

/// @details The current paint (the Style column's my_* state) onto one shape, by the same rules
/// SetGraphics() applies to a stick: the whole brush, the whole pen paint through CopyPenPaint().
void MyView::ApplyStyleToShape(StickData *stick, int shape_index, int attribute) const
{
    VectorShape &shape = stick->vector_shapes[shape_index];
    if(attribute == ATTRIBUTE_PENCOLOR || attribute == ATTRIBUTE_BRUSHCOLOR)
        StickGraphicsItem::SetPaintFollows(stick, stick->Paint(shape_index), my_brush_follows_stick);
    if(attribute == ATTRIBUTE_PENCOLOR){
        CopyPenPaint(&shape.pen, my_pen);
        shape.stroke_brush = my_stroke_brush;
    }
    else if(attribute == ATTRIBUTE_PENWIDTH)
        shape.pen.setWidthF(my_pen.widthF());
    else if(attribute == ATTRIBUTE_BRUSHCOLOR){
        shape.brush = my_brush;
        shape.texture_tiled = my_texture_tiled;
    }
}

/**
 * @brief Bucket click: gives the topmost visible shape under @p scene_pos the current fill
 *        and/or border, as one undo step.
 * @return false when no shape is there.
 * @details Backs VT_FILL, VT_STROKE and VT_FILL_STROKE. The bucket copies the whole border (paint
 * and width), unlike SetGraphics() which applies one attribute at a time. The clicked shape also
 * becomes the current layer row.
 */
bool MyView::BucketVectorShape(const QPointF &scene_pos, bool fill, bool stroke)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return false;
    const int idx = ShapeAt(*s, scene_pos, PolyPickRadius());
    if(idx < 0)
        return false;
    StoreUndo();
    if(fill)
        ApplyStyleToShape(s, idx, ATTRIBUTE_BRUSHCOLOR);
    if(stroke){
        ApplyStyleToShape(s, idx, ATTRIBUTE_PENCOLOR);
        ApplyStyleToShape(s, idx, ATTRIBUTE_PENWIDTH); // the bucket gives the whole border
    }
    my_animation->vector_shape_row = idx;
    VectorEdited(s);
    my_animation->UpdateStyleControls(); // the sliders now echo this shape's paint
    return true;
}

/// @details @p delta > 0 moves towards the front (a higher index is drawn later). The shape being
/// drawn is finished first, so the pen never keeps an index that moved.
bool MyView::MoveVectorShape(int index, int delta)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return false;
    EndVectorShape();
    if(index < 0 || index >= s->vector_shapes.size())
        return false;
    const int target = qBound(0, index + delta, int(s->vector_shapes.size()) - 1);
    if(target == index)
        return false;
    StoreUndo();
    ReorderVectorShape(s->vector_shapes, index, target);
    s->view->selected_vector_nodes.clear();
    my_animation->vector_shape_row = target;
    VectorEdited(s);
    return true;
}

/**
 * @brief Deletes the shapes at @p indices, as one undo step.
 * @return false when there is no vector stick or no index was given.
 * @details Removes from the highest index down so earlier removals do not shift later ones, and
 * finishes the shape the pen is drawing first. A shape that used a deleted one as its mask is
 * left unmasked (RemoveVectorShape()). Backs the vector panel's delete button.
 */
bool MyView::DeleteVectorShapes(QList<int> indices)
{
    StickData *s = VectorStick();
    if(s == nullptr || indices.isEmpty())
        return false;
    EndVectorShape();
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    StoreUndo();
    for(int idx : indices){
        if(idx < 0 || idx >= s->vector_shapes.size())
            continue;
        RemoveVectorShape(s->vector_shapes, idx);
        DropShapeFromSelection(s->view->selected_vector_nodes, idx);
    }
    my_animation->vector_shape_row = qMin(my_animation->vector_shape_row, int(s->vector_shapes.size()) - 1);
    VectorEdited(s);
    return true;
}

/**
 * @details The mirror is built in the scene, so "horizontal" is the screen's whatever the stick's
 * angle, and conjugated through PolygonTransform() into the stick's frame (ApplyVectorTransform()'s
 * rule). MapNode() mirrors the handles with their anchors. Backs the vector panel's flip buttons.
 */
bool MyView::FlipVectorShapes(const QList<int> &indices, bool horizontal)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return false;
    EndVectorShape();
    const QTransform to_scene = s->PolygonTransform();
    QRectF box;
    QList<int> valid;
    for(int idx : indices)
        if(idx >= 0 && idx < s->vector_shapes.size() && !valid.contains(idx)){
            valid << idx;
            box |= VectorPath(s->vector_shapes[idx], to_scene).boundingRect();
        }
    if(valid.isEmpty())
        return false;
    StoreUndo();
    const QTransform local = to_scene * ScreenMirror(box.center(), horizontal) * to_scene.inverted();
    for(int idx : valid)
        s->vector_shapes[idx] = MapShape(s->vector_shapes[idx], local);
    VectorEdited(s);
    return true;
}

/**
 * @brief Shows or hides one shape, as one undo step.
 * @details Hiding also drops the shape's anchors from the selection, so a later Delete cannot
 * remove something the user cannot see. No-op when the state is unchanged.
 */
void MyView::SetVectorShapeVisible(int index, bool visible)
{
    StickData *s = VectorStick();
    if(s == nullptr || index < 0 || index >= s->vector_shapes.size()
            || s->vector_shapes[index].visible == visible)
        return;
    StoreUndo();
    s->vector_shapes[index].visible = visible;
    if(!visible){
        // a hidden shape's anchors can't stay selected: Delete would remove what nobody sees
        QSet<QPair<int,int>> &selection = s->view->selected_vector_nodes;
        for(auto it = selection.begin(); it != selection.end(); )
            it = it->first == index ? selection.erase(it) : std::next(it);
    }
    VectorEdited(s);
}

/**
 * @brief Renames one shape, as one undo step.
 * @details The name is only a layer-row label, so nothing is repainted: it just tells the panel
 * to rebuild its rows. No-op when the name is unchanged.
 */
void MyView::RenameVectorShape(int index, const QString &name)
{
    StickData *s = VectorStick();
    if(s == nullptr || index < 0 || index >= s->vector_shapes.size()
            || s->vector_shapes[index].name == name)
        return;
    StoreUndo();
    s->vector_shapes[index].name = name;
    emit VectorShapesChanged();
}

/// @details The panel greys out the masks that would close a loop, but the check lives here, where
/// every caller goes through it: a shape masked by itself, through any chain, would need its own
/// pixels before it has them. No mask means no inversion either.
bool MyView::SetVectorShapeMask(int index, int mask, bool inverted)
{
    StickData *s = VectorStick();
    if(s == nullptr || !MaskChangeAllowed(s->vector_shapes, index, mask, inverted))
        return false;
    StoreUndo();
    s->vector_shapes[index].mask = mask;
    s->vector_shapes[index].mask_inverted = inverted;
    VectorEdited(s);
    return true;
}

/// @details The three depth edits end the same way: VectorEdited(), then Frame::Refresh() like
/// the stick Depth buttons, which re-adds the frame's views in total_sticks order. A shape layer
/// made by the edit would otherwise sit last in the scene and win every tie with a stick at the
/// same depth until the next frame change; re-added, it stacks right after its own stick.
void MyView::SetVectorDepthEnabled(bool enabled)
{
    StickData *s = VectorStick();
    if(s == nullptr || s->vector_depth_enabled == enabled)
        return;
    StoreUndo();
    s->vector_depth_enabled = enabled;
    VectorEdited(s);
    my_animation->CurrentFrame()->Refresh();
}

/// @details Stored as an offset from the stick's z (VectorShape::depth_offset). A depth closer
/// to the stick's than the spin box can express (it has two decimals, and z is often a float
/// rounded value such as 1.0099999) is the stick's: the shape goes back to the layer order
/// instead of onto a layer of its own a hair away.
void MyView::SetVectorShapeDepth(const QList<int> &indices, double depth)
{
    StickData *s = VectorStick();
    if(s == nullptr || indices.isEmpty())
        return;
    const double offset = DepthOffset(depth, s->z);
    StoreUndo();
    for(int idx : indices)
        if(idx >= 0 && idx < s->vector_shapes.size())
            s->vector_shapes[idx].depth_offset = offset;
    VectorEdited(s);
    my_animation->CurrentFrame()->Refresh();
}

/**
 * @brief Puts every shape back at the stick's own depth, as one undo step.
 * @details Zeroes each shape's depth_offset so the layer order decides again. Returns without an
 * undo step when no shape had an offset.
 */
void MyView::ResetVectorShapeDepths()
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return;
    bool any_offset = false;
    for(const VectorShape &shape : s->vector_shapes)
        any_offset = any_offset || shape.depth_offset != 0;
    if(!any_offset)
        return; // nothing to restore: no empty undo step
    StoreUndo();
    for(VectorShape &shape : s->vector_shapes)
        shape.depth_offset = 0;
    VectorEdited(s);
    my_animation->CurrentFrame()->Refresh();
}

/// @details The buffer holds the shapes in SCENE space, so a paste can put them back where they
/// were drawn whatever stick receives them. It is a plain value list: replaced whole by the next
/// copy, freed with the view, and its textures shared copy-on-write with the source. A mask is
/// kept only when its shape is copied too, and then names that shape's place in the buffer.
int MyView::CopyVectorShapes(QList<int> indices)
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return 0;
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    const QTransform to_scene = s->PolygonTransform();
    QList<VectorShape> copied;
    QList<int> sources; // the stick index each copied shape came from
    for(int idx : indices)
        if(idx >= 0 && idx < s->vector_shapes.size()){
            copied << MapShape(s->vector_shapes[idx], to_scene);
            sources << idx;
        }
    if(copied.isEmpty())
        return 0; // nothing selected: the previous copy stays
    KeepCopiedMasks(copied, sources);
    vector_clipboard = copied;
    return copied.size();
}

/**
 * @brief Pastes vector_clipboard on top of the current vector stick's shapes, where they were
 *        drawn, as one undo step.
 * @return an empty string on success, or why nothing was pasted.
 * @details The clipboard is in scene space and is mapped into the receiving stick's local space,
 * so it works across sticks and frames. It is left intact for repeated pastes.
 */
QString MyView::PasteVectorShapes()
{
    StickData *s = VectorStick();
    if(s == nullptr)
        return tr("Select a vector stick to paste the shapes into.");
    if(vector_clipboard.isEmpty())
        return tr("No shape has been copied yet.");
    EndVectorShape();
    StoreUndo();
    const QTransform to_local = s->PolygonTransform().inverted();
    const int first = s->vector_shapes.size();
    for(const VectorShape &shape : vector_clipboard){
        s->vector_shapes << MapShape(shape, to_local); // on top, in their copied order
        if(shape.mask >= 0)
            s->vector_shapes.last().mask = first + shape.mask; // a buffer place, onto the pasted block
    }
    my_animation->vector_shape_row = s->vector_shapes.size() - 1;
    VectorEdited(s);
    return QString();
}
