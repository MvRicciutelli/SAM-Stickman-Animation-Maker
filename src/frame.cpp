#include "frame.h"
#include "framepresenter.h"
#include <QHash>
#include <QtAlgorithms>
#include <QListWidget>
#include <QDebug>
#include <QPainter>
#include <QFont>
#include "uiItems.h"
extern QListWidget * my_stick_figure_widget_list;
Frame::Frame()
{
    frame_icon       = new QIcon();
    icon_img         = new QPixmap(50,50);
    current_stick_figure = nullptr;
}
Frame::~Frame(){
    for(StickFigure* S: stick_figures)
    {
        delete S;
    }
    delete icon_img;
    delete frame_icon;
    //delete render_img;
}
// da Phase 2b questa funzione viene chiamata solo dai percorsi UI vivi (Widget::AddStick
// e i paste): la deserializzazione non passa più di qui (vedi PopulateLiveFrame), quindi
// le guardie su libFlag/copyFlag/loadingAnimationFlag sono cadute con i rispettivi flag
StickFigure* Frame::AddStickFigure(QListWidget * my_list_widget, QString name)
{
    QString myName;
    if(name.count()== 0){
        int intName = 0;
        if(!stick_figures.isEmpty()){
            intName = my_stick_figure_widget_list->currentRow()+1;
        }
        // QString::asprintf è statica: chiamarla su un'istanza ne scartava il risultato
        // e il layer restava senza nome invece di ricevere il numero progressivo previsto
        myName = QString::number(intName);
    }
    else{
        myName = name;
    }
    //deseleziona graficamente nel viewport

    QListWidgetItem * addedItem = new QListWidgetItem();

    if(current_stick_figure!=nullptr)
    {
        if(!stick_figures.isEmpty() && !current_stick_figure->stick_list.isEmpty())
        {
            current_stick_figure->Highlight(false); //de highlight old selection
        }
    }
    stick_figure_buffer = new StickFigure(addedItem);
    stick_figures.append(stick_figure_buffer);
    //seleziona l'ordine z in base all'ordine di creazione
    stick_figure_buffer->base_z = stick_figures.count();
    //aggiorna lo stickfigure corrente
    current_stick_figure = stick_figure_buffer;
    current_stick_figure->name = myName;
    QVariant newData(QVariant::fromValue(current_stick_figure));
    addedItem->setData(Qt::UserRole,newData);
    addedItem->setData(Qt::DisplayRole,myName);
    addedItem->setIcon(*current_stick_figure->stick_figure_icon);
    my_list_widget->insertItem(my_list_widget->currentRow()+1,addedItem);
    // update current stickfigure
    current_stick_figure->Highlight(false); //de highlight old selection
    current_stick_figure->Highlight(true); //highlight new one
    // update current stick
    scene->clearSelection(); //clear scene selection
    if(!current_stick_figure->stick_list.isEmpty())
    {
        SelectStick(current_stick_figure); // puo essere ridontante in quanto ci sta la callback di sticklayerView_currentItemChanged//update selected stick
    }
    int tempIndex = my_list_widget->currentRow();
    my_list_widget->clearSelection();
    addedItem->setSelected( true);
    my_list_widget->setCurrentRow(tempIndex+1);
    current_stick_figure->scene = scene;

    return stick_figure_buffer;
}
// Frame::AddStickFigureToLibrary è stato eliminato (Phase 2b): la libreria contiene
// StickFigureData e viene gestita interamente da MyView::AddStickFigureToLibrary
StickFigure* Frame::RemoveStickFigure(StickFigure* to_remove)
{
    if(stick_figures.count() > 0)
    {
        stick_figures.removeAll(to_remove);
        delete to_remove;
        if(!stick_figures.isEmpty())
            current_stick_figure = stick_figures[0];
        else
        {
            qDebug("removed all sticks");
            current_stick_figure = nullptr;
        }
        stick_figure_buffer = current_stick_figure;

    }
    return current_stick_figure;
}
StickData *Frame::SelectStick(StickFigure* S, StickData* s)
{
    int stickIdx = 0;
    if(s!=nullptr){
        if(S->stick_list.contains(s))
            stickIdx = S->stick_list.indexOf(s);
    }
    S->Highlight(true);
    if(S->stick_list[stickIdx]->view)
        S->stick_list[stickIdx]->view->setSelected(true);
    S->current_stick = S->stick_list[stickIdx];
    if(S->current_stick->view)
        S->current_stick->view->selected = true;

    return S->stick_list[stickIdx];
}
void Frame::Refresh(int mode){
    for(StickData*s:total_sticks){
        if(s->view)
            scene->removeItem(s->view);
    }
    for(StickData*s:total_sticks){
        if(s->view)
            scene->addItem(s->view);
    }
    for(StickFigure*S:stick_figures){
        S->Refresh(mode);
    }
    SyncLayerEffects(); // the remove/re-add above took every view out of its layer group
}

void Frame::SyncLayerEffects()
{
    for(StickFigure *S : stick_figures)
        S->SyncLayerGroup();
}
// Frame::SelectStick(QPointF) è stato eliminato nel safety sweep: nessun chiamante
// (la selezione per punto passa da Animation::UpdateSelection(QPointF)) e conteneva
// una dereferenziazione di puntatore non inizializzato su un frame senza figure
/**
 * @details Snapshot copy of a live frame into pure data: every figure is extracted,
 * then the frame-wide z-order list and the current-figure pointer are remapped onto
 * the data copies (a figure stick missing from that list goes on top), each copy's `order`
 * and the copy's num_of_items taken from that list.
 * Replaces the serialize-to-QBuffer idiom for undo snapshots and frame copy/paste — no
 * stream, no flags. The file writer goes through here too (operator<<).
 */
FrameData *ExtractFrameData(const Frame &source_frame)
{
    FrameData *data = new FrameData();
    data->frame_number = source_frame.frame_number;
    data->name = source_frame.name;
    QHash<const StickData*, StickData*> live_to_data;
    for (StickFigure *figure : source_frame.stick_figures) {
        StickFigureData *figure_data = ExtractStickFigureData(*figure);
        data->stick_figures.append(figure_data);
        for (int i = 0; i < figure->stick_list.count(); i++)
            live_to_data.insert(figure->stick_list[i], figure_data->stick_list[i]);
        if (figure == source_frame.current_stick_figure)
            data->current_stick_figure = figure_data;
    }
    for (StickData *ordered_stick : source_frame.total_sticks) {
        // take(): a stale entry (not in any figure) is skipped, a repeated one is listed once
        StickData *mapped = live_to_data.take(ordered_stick);
        if (mapped)
            data->total_sticks.append(mapped);
    }
    // a figure stick not listed yet (a TEXT stick while its text dialog runs, a half-drawn stick)
    // goes on top, where the live list appends it next; left out, it kept order 0 and the rebuild
    // doubled the stick at slot 0
    if (!live_to_data.isEmpty())
        for (StickFigureData *figure_data : data->stick_figures)
            for (StickData *s : figure_data->stick_list)
                if (!data->total_sticks.contains(s))
                    data->total_sticks.append(s);
    // the copies take their position in the list, not the live `order`: only UpdateFrameOrder()
    // (StoreUndo()) refreshes that, so a stick drawn or pasted since kept a stale one, and every
    // rebuild from it (PopulateLiveFrame() for paste/undo, the file reader) doubled one stick and
    // lost another
    for (int i = 0; i < data->total_sticks.count(); i++)
        data->total_sticks[i]->order = i;
    data->num_of_items = data->total_sticks.count();
    return data;
}

/**
 * @details Rebuilds a live frame's content from data, replicating what the legacy
 * operator>> did per configuration: one live figure per data figure (created directly,
 * NOT via AddStickFigure — no list-widget or selection side effects, MoveToFrame()
 * rebuilds those for the displayed frame), total_sticks rebuilt from each stick's order
 * with the legacy out-of-range guard, current selection restored from the data record
 * with the legacy bounds checks.
 */
void PopulateLiveFrame(Frame *target_frame, const FrameData &source_data,
                       bool attach_to_scene, bool update_icons)
{
    target_frame->num_of_items = source_data.num_of_items;
    target_frame->frame_number = source_data.frame_number;
    target_frame->name = source_data.name;
    target_frame->total_sticks.clear();
    for (StickFigureData *figure_data : source_data.stick_figures) {
        // linked_item stays nullptr: the only QListWidgetItem a figure may own is the one
        // INSERTED in the layer list, and MoveToFrame() creates it for the displayed frame
        // only (reassigning linked_item). Creating one here left it without an owner: never
        // inserted, never deleted, and its pointer overwritten by MoveToFrame(): one leaked
        // QListWidgetItem per figure on every undo/redo restore, paste and load
        StickFigure *figure = new StickFigure(nullptr);
        target_frame->stick_figures.append(figure);
        figure->base_z = target_frame->stick_figures.count();
        figure->scene = target_frame->scene;
        target_frame->current_stick_figure = figure;
        PopulateLiveStickFigure(figure, *figure_data, attach_to_scene, update_icons);
        for (StickData *s : figure->stick_list)
            target_frame->total_sticks.append(s);
    }
    for (StickFigure *figure : target_frame->stick_figures) {
        for (StickData *s : figure->stick_list) {
            // s->order is assumed to form a perfect permutation 0..count-1: if for some reason it
            // does not (e.g. never went through UpdateFrameOrder()), without this check we write
            // out of total_sticks' bounds (heap corruption, a crash that does not show at once)
            if (s->order >= 0 && s->order < target_frame->total_sticks.count())
                target_frame->total_sticks[s->order] = s;
        }
    }
    // restore the current selection by mapping the data record's pointers onto the indices
    // of the live figures just created (the target starts with no figures, so it is 1:1)
    target_frame->current_stick_figure = nullptr;
    int figure_index = source_data.stick_figures.indexOf(source_data.current_stick_figure);
    if (source_data.current_stick_figure && figure_index >= 0 && figure_index < target_frame->stick_figures.length()) {
        int stick_index = source_data.current_stick_figure->stick_list.indexOf(source_data.current_stick_figure->current_stick);
        if (stick_index >= 0 && stick_index < target_frame->stick_figures[figure_index]->stick_list.length()) {
            target_frame->current_stick_figure = target_frame->stick_figures[figure_index];
            target_frame->current_stick_figure->current_stick = target_frame->current_stick_figure->stick_list[stick_index];
        }
    }
}

/**
 * @details Wrapper kept for the whole-animation file save path (Animation's
 * operator<< streams every frame through here). Byte layout unchanged.
 */
QDataStream & operator<< (QDataStream& stream, const Frame& my_frame){
    FrameData *data = ExtractFrameData(my_frame);
    stream << *data;
    delete data;
    return stream;
}

/**
 * @details Wrapper kept for the whole-animation file load path: sticks stay detached
 * and icons unrendered (the historical loadingAnimationFlag behavior) because
 * MoveToFrame() attaches and refreshes the frame that actually gets displayed.
 */
QDataStream & operator>> (QDataStream& stream, Frame& my_frame){
    FrameData data;
    stream >> data;
    PopulateLiveFrame(&my_frame, data, false, false);
    return stream;
}
float Frame::MinMaxZ(int option){
    if(total_sticks.isEmpty())
        return 0;
    float peak = total_sticks[0]->z;
    for(StickData*s:total_sticks){
        if(option){
            if(s->z>peak)
                peak = s->z;
        }
        else{
            if(s->z<peak)
                peak = s->z;
        }
    }
    return peak;
}
void Frame::StickfigureToBottom(StickFigure* S){
    S->UpdateZ(MinMaxZ(0));
    int min = -1;
    for(int j = total_sticks.length()-1;j>min;j--){
        if(S->stick_list.contains(total_sticks[j])){
            total_sticks.move(j,0);
            min++;
            j++;
        }
    }

}
void Frame::StickfigureToTop(StickFigure* S){
    S->UpdateZ(MinMaxZ(1));
    int max = total_sticks.length()-1;
    for(int j = 0; j<max;j++){
        if(S->stick_list.contains(total_sticks[j])){
            total_sticks.move(total_sticks.indexOf(total_sticks[j]),max);
            j--;
            max--;
        }
    }

}

void Frame::StickfigureAboveBelow(StickFigure* to_move, StickFigure *previous, int mode){

    mode == 1?to_move->UpdateZ(previous->MaxZ()): to_move->UpdateZ(previous->MinZ());
    int peakIdx = 0;
    QList<StickData*> sticksToMove;
    if(mode == 1){
        for(int j = total_sticks.length()-1; j >-1 ;j--){
            if(previous->stick_list.contains(total_sticks[j])){
                peakIdx = j; // il più alto che deve superare to_move
                break;
            }
        }
        for(StickData*s:to_move->stick_list){
            if(total_sticks.indexOf(s)<peakIdx)
                sticksToMove.append(s);
        }
        for(StickData*s:sticksToMove){
            total_sticks.move(total_sticks.indexOf(s),peakIdx);
        }
    }
    else{
        for(int j = 0; j<total_sticks.length();j++){
            if(previous->stick_list.contains(total_sticks[j])){
                peakIdx = j; // il piu basso, sotto al quale si deve abbassare il to_move
                break;
            }
        }
        for(StickData*s:to_move->stick_list){
            if(total_sticks.indexOf(s)>peakIdx)
                sticksToMove.prepend(s);
        }
        for(StickData*s:sticksToMove){
            total_sticks.move(total_sticks.indexOf(s),peakIdx);
        }
    }


}
/**
 * @details Since Phase 2c the render clones need their own StickData (see
 * StickFigure::UpdateIcon() for why) — cloned, wrapped, rendered, then the views are
 * freed via icoScene.clear() BEFORE the cloned data (~stick reads data->view).
 */
void Frame::UpdateIcon()
{
    //crea una scena fittizia, falla bianca e delle stesse dimensioni di quella principale
    QGraphicsScene icoScene;
    icon_img->fill(Qt::white);
    icoScene.setBackgroundBrush(QBrush(QColor(Qt::white)));
    icoScene.setSceneRect(scene->sceneRect());
    // con il genitore ricollegato: è da lì che la trasformazione globale di un antenato arriva
    QList<StickData*> renderClones;
    for(StickFigure *S:stick_figures)
        renderClones += CloneForRender(S->stick_list);
    for(StickData* clone: renderClones)
        icoScene.addItem(new StickGraphicsItem(clone));
    // crea un painter che disegni sull'immagine
    QPainter painter(icon_img);
    // renderizza dalla scena sull'immagine mediante il painter
    icoScene.render(&painter);
    painter.end();
    // etichetta (numero + eventuale nome) e aggiornamento dell'item: vedi UpdateLabel()
    UpdateLabel();
    icoScene.clear();
    qDeleteAll(renderClones);
}

/**
 * @details Draws the label band directly onto the rendered thumbnail (dark strip at the
 * bottom, white text over it) instead of relying on the QListWidgetItem's own label, which
 * did not show reliably with the frame list's icon layout. The band is painted FULLY
 * OPAQUE so this function can be called repeatedly on the same pixmap (a rename, a
 * renumbering) and overwrite the previous label instead of letting it show through. The
 * text is elided to the thumbnail width, so a long name cannot widen the list rows.
 */
void Frame::UpdateLabel()
{
    if(linked_item == nullptr)
        return;
    QPainter painter(icon_img);
    QRectF label_band(0, icon_img->height()-14, icon_img->width(), 14);
    painter.fillRect(label_band, QColor(0,0,0));
    painter.setPen(Qt::white);
    QFont label_font = painter.font();
    label_font.setPointSize(8);
    painter.setFont(label_font);
    QString label = name.isEmpty() ? QString::number(frame_number)
                                   : QString::number(frame_number) + " " + name;
    painter.drawText(label_band, Qt::AlignCenter,
                     painter.fontMetrics().elidedText(label, Qt::ElideRight, int(label_band.width())));
    painter.end();
    delete frame_icon;
    frame_icon = new QIcon(*icon_img);
    linked_item->setIcon(*frame_icon);
    linked_item->setData(Qt::DisplayRole, QString()); // numero e nome sono già nell'iconea: evita di mostrarli due volte
}

void Frame::UpdateRender(){
    /* obsoleto, vedi storico pre-Phase-2c */
}
/**
 * @details Since Phase 4 removed undoFlag, this is a plain qDeleteAll: ~StickFigure()
 * is now the single, unconditional owner of stick cleanup (scene removal and the
 * sticks themselves), so there is nothing left for this
 * function to duplicate.
 */
void Frame::ClearFrame(){
    qDeleteAll(stick_figures);
    stick_figures.clear();

}

void Frame::NormalizeDepth()
{


}
void Frame::CleanTotalSticks(void){
    QList<StickData*> temp;
    for(StickFigure* S:stick_figures){
        for(StickData *s:S->stick_list){
            if(!total_sticks.contains(s)){
                total_sticks.insert(s->order,s);
                temp.append(s);

            }
        }
    }
    for(StickData*s:total_sticks){
        if(!temp.contains(s)){
            total_sticks.removeAll(s);
        }
    }
}
