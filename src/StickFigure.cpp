#include "StickFigure.h"
#include "framepresenter.h"

#include <QtAlgorithms>
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QSet>
#include <QVector2D>
#include <algorithm>
// StickFigure work in the one active scene
extern QGraphicsRectItem* my_rect;
// stato di inizio gesto rotate/scale (vedi StickFigure.h): prima erano globali liberi in myview.cpp
bool StickFigure::start_stick_figure_rotation = false;
bool StickFigure::start_stick_figure_scale = false;

// Group D bug 2: un cambio di master inverte la spina di alcuni stick (scambio p1<->p2).
// I vertici di POLYGON/MULTILINE sono memorizzati normalizzati rispetto al frame della
// spina (StickData::PolygonTransform), quindi lo scambio li ribalterebbe/deformerebbe.
// Questi due helper catturano le posizioni di scena dei vertici PRIMA dello scambio e le
// ri-normalizzano DOPO, così la forma resta ferma. Gli stick non-vertice restituiscono
// una lista vuota e ReanchorVertexScenePositions() non fa nulla, lasciando intatta la
// logica esistente sui tipi immagine.
static QList<QPointF> CaptureVertexScenePositions(StickData *s)
{
    QList<QPointF> pts;
    if(s->stick_type == StickData::VECTOR){
        // VECTOR: per anchor, the point and its two handles (offsets: their tips are captured)
        QTransform t = s->PolygonTransform();
        for(const VectorShape &shape : s->vector_shapes)
            for(const VectorNode &node : shape.nodes)
                pts << t.map(node.pos) << t.map(node.pos + node.in_handle)
                    << t.map(node.pos + node.out_handle);
        return pts;
    }
    if(s->stick_type != StickData::POLYGON && s->stick_type != StickData::MULTILINE)
        return pts;
    // MULTILINE: anche gli estremi DISEGNATI, in testa e in coda — con una Stick Transform non
    // sono quelli della spina, e la trasformazione riletta sulla spina invertita li sposterebbe
    if(s->stick_type == StickData::MULTILINE)
        pts.append(s->DrawnLine().p1());
    QTransform t = s->PolygonTransform();
    for(const QPointF &p : s->polygon_points)
        pts.append(t.map(p));
    if(s->stick_type == StickData::MULTILINE)
        pts.append(s->DrawnLine().p2());
    return pts;
}
static void ReanchorVertexScenePositions(StickData *s, QList<QPointF> scene_pts)
{
    if(scene_pts.isEmpty())
        return;
    if(s->stick_type == StickData::MULTILINE){
        // p1/p2 sono capo/coda della spezzata: scambiandoli va invertito anche l'ordine
        // dei vertici interni (e dei loro width/curvature) per ritracciare la stessa forma
        std::reverse(scene_pts.begin(), scene_pts.end());
        std::reverse(s->vertex_widths.begin(), s->vertex_widths.end());
        std::reverse(s->vertex_curvatures.begin(), s->vertex_curvatures.end());
        QList<qint32> caps = s->MultilineCaps(); // materializzata: i default dipendono dall'albero
        std::reverse(caps.begin(), caps.end());
        s->vertex_caps = caps;
        // e anche i rami: stessi lati, indici rovesciati, albero ri-radicato sul nuovo P1
        QList<qint32> parents = s->MultilineParents();
        int n = parents.length();
        QList<qint32> reversed(n);
        for(int i = 0; i < n; i++)
            reversed[n-1-i] = parents[i] < 0 ? -1 : n-1-parents[i];
        s->vertex_parents = StickData::ReRootTree(reversed, 0);
        // gli estremi disegnati, ora invertiti, riposizionano la spina (identica a quella già
        // scambiata dal chiamante quando non c'è trasformazione); restano gli interni
        s->SetDrawnLine(QLineF(scene_pts.first(), scene_pts.last()));
        scene_pts = scene_pts.mid(1, scene_pts.length() - 2);
    }
    // img_angle deve tornare a tracciare la direzione della (nuova) spina, come dopo un
    // disegno/Manipulate (stessa formula). Se lo lasciassimo sfasato di 180° dallo scambio
    // p1<->p2, il rendering statico resterebbe corretto (i vertici sono ribaccati qui sotto
    // rispetto a QUESTO img_angle) ma StickGraphicsItem::Rotate() riscrive img_angle dalla
    // direzione al primo trascinamento: i polygon_points, normalizzati rispetto all'angolo
    // sfasato, salterebbero di colpo (Group D follow-up). Ricalcolo PRIMA di ribaccare.
    s->img_angle = -atan2(s->my_line.dx(), s->my_line.dy())*180/M_PI;
    QTransform inv = s->PolygonTransform().inverted();
    if(s->stick_type == StickData::VECTOR){
        int k = 0; // CaptureVertexScenePositions()'s order: anchor, in handle tip, out handle tip
        for(VectorShape &shape : s->vector_shapes)
            for(VectorNode &node : shape.nodes){
                if(k + 2 >= scene_pts.length())
                    return;
                node.pos = inv.map(scene_pts[k]);
                node.in_handle = inv.map(scene_pts[k + 1]) - node.pos;
                node.out_handle = inv.map(scene_pts[k + 2]) - node.pos;
                k += 3;
            }
        return;
    }
    for(int i = 0; i < s->polygon_points.length() && i < scene_pts.length(); i++)
        s->polygon_points[i] = inv.map(scene_pts[i]);
}
/**
 * @details Unconditional since Phase 4's undoFlag removal: every StickFigure that
 * exists is guaranteed live (scratch/buffer figures are StickFigureData since Phase
 * 2b, never a StickFigure), so this destructor is the single, sole owner of its
 * sticks' cleanup. Since Phase 2c a stick's view and data are separate objects —
 * DetachView() frees the view (if any; sticks straight out of PopulateLiveStickFigure()
 * with attach_to_scene=false have none), then `delete s` frees the data.
 */
StickFigure::~StickFigure()
{
    for(StickData* s: stick_list)
    {
        if(s->view)
            FramePresenter::DetachView(s,scene);
        delete s;
    }
    delete layer_group; // after the views: a QGraphicsItem deletes the children it still has
    delete icon_img;
    delete stick_figure_icon;
}

/// @details The views leave the group with setParentItem(nullptr), which keeps them in the
/// group's scene as top-level items; only then is the (now childless) group deleted. The
/// group's z follows the figure's top stick (LayerGroupItem::UpdateZ()).
void StickFigure::SyncLayerGroup()
{
    if(!layer_options.IsActive()){
        DropLayerGroup();
        return;
    }
    QGraphicsScene *target = nullptr;
    for(StickData *s : stick_list){
        if(s->view && s->view->scene()){
            target = s->view->scene();
            break;
        }
    }
    if(target == nullptr)
        return; // not on screen: MoveToFrame()/Refresh() sync it when it is
    if(layer_group != nullptr && layer_group->scene() != target)
        DropLayerGroup(); // removeItem() would leave stale index entries (DropLayerGroup())
    if(layer_group == nullptr){
        layer_group = new LayerGroupItem();
        layer_group->effect->live = true;
        target->addItem(layer_group);
    }
    layer_group->effect->SetOptions(layer_options);
    for(StickData *s : stick_list)
        if(s->view && s->view->scene() == target && s->view->parentItem() != layer_group)
            s->view->setParentItem(layer_group);
    layer_group->UpdateZ();
}

/// @details The group's boundingRect() is its children's, which changes whenever a stick moves,
/// without a prepareGeometryChange() on the group, so the scene's BSP index keeps the group under
/// an old rect. QGraphicsScene::removeItem() unindexes it under its CURRENT rect: leaves covered
/// only by the old one keep the pointer, and the next repaint there draws the off-scene group,
/// whose LayerEffect::drawSource() dereferences its null scene (crash after leaving a frame whose
/// layer had effects and a moved stick). Deleting the item instead purges it from every leaf.
/// The views leave first: a QGraphicsItem deletes its children. The child list is re-read every
/// time: un-parenting a view runs its SyncShapeLayers(), which may delete sibling depth items,
/// so a copy taken once could hold freed pointers.
void StickFigure::DropLayerGroup()
{
    if(layer_group == nullptr)
        return;
    while(!layer_group->childItems().isEmpty())
        layer_group->childItems().constFirst()->setParentItem(nullptr);
    delete layer_group;
    layer_group = nullptr;
}
// questa funzione aggiorna l'iconea del livello: da Phase 2b è chiamata solo su figure
// vive (le figure di libreria sono StickFigureData e hanno il loro render in myview.cpp)
/**
 * @details Since Phase 2c the render clones need their own StickData (a stick view is
 * never allowed to share a live stick's data — it would steal its `view` back-pointer
 * via the constructor's wiring), so this clones each stick's data first. The cloned
 * data is freed explicitly with `icoScene.clear()` BEFORE `qDeleteAll(clones)` — the
 * clone stick views' destructor reads `data->view`, so the data must outlive them.
 */
void StickFigure::UpdateIcon()
{
    //crea una scena fittizia, falla bianca e delle stesse dimensioni di quella principale
    QGraphicsScene icoScene;
    icon_img->fill(Qt::white);

    icoScene.setSceneRect(scene->sceneRect());
    icoScene.setBackgroundBrush(QBrush(QColor(Qt::white)));
    // ora clona tutti gli stick nello stickfigure e aggiungili alla scena fittizia
    // (addItem rende la scena proprietaria dei cloni: non vanno cancellati a mano,
    // altrimenti verrebbero distrutti due volte quando icoScene esce di scope)
    // con il genitore ricollegato: è da lì che la trasformazione globale di un antenato arriva
    // ponytail: the thumbnail ignores layer_options (as do frame icons and onion skins);
    // wrap the clones in a LayerGroupItem like ImageExport::RenderFrame() if it should show them
    QList<StickData*> renderClones = CloneForRender(stick_list);
    for(StickData* clone: renderClones)
        icoScene.addItem(new StickGraphicsItem(clone));
    // crea un painter che disegni sull'immagine
    QPainter painter(icon_img);
    // renderizza dalla scena sull'immagine mediante il painter
    icoScene.render(&painter);
    // imposta l'iconea
    delete stick_figure_icon;
    stick_figure_icon = new QIcon(*icon_img);
    // una figura ricostruita da PopulateLiveFrame() non ha ancora una riga nella lista layer
    // (la crea MoveToFrame() per il frame mostrato): l'icona è comunque pronta in
    // stick_figure_icon, che è quello che quella riga leggerà quando esisterà
    if(linked_item)
        linked_item->setIcon(*stick_figure_icon);
    // libera prima le view (icoScene le possiede) poi i dati clonati (view non owning)
    icoScene.clear();
    qDeleteAll(renderClones);
}
StickFigure::StickFigure(QListWidgetItem* item)
{
    p0          =  QPointF(0,0);
    p1          =  QPointF(0,0);
    line_buffer  =  QLineF(p0,p1);
    draw_count   =  0;
    master_stick =   nullptr;
    current_stick = nullptr;
    linked_item  = item;
    stick_figure_icon = new QIcon();
    icon_img         = new QPixmap(50,50);
    master_stick = nullptr;
}
StickFigure::StickFigure()
{
    p0          =  QPointF(0,0);
    p1          =  QPointF(0,0);
    line_buffer  =  QLineF(p0,p1);
    draw_count   =  0;
    master_stick =   nullptr;
    current_stick = nullptr;
    stick_figure_icon = new QIcon();
    icon_img         = new QPixmap(50,50);
    master_stick = nullptr;
}
/**
 * @details Since Phase 2c only builds the StickData for the stick being drawn — no
 * view exists yet. The caller (MyView::DrawCmd()) attaches one via
 * FramePresenter::AttachView() right after this returns, then paints the master
 * handle green if this turned out to be the figure's first stick (moved out of here:
 * doing it required a view, which didn't exist yet at this point).
 */
void StickFigure::StartDrawing(QPointF *point, QPen pen, QBrush brush)
{
    if(stick_list.isEmpty()) // se è il primo stick dello stickfigure
    {
        p0 = *point;
    }
    else //se ci sono altri stick in questo stickfigure i dalla estremità più vicinaz al click
    {
        parent_buffer = stick_list[SelectOrigin(point)]; //seleziona genitore (potremmo già farlo al rigo precedente visto che la funzione viene chiamata)
        if(selecting_origin)
            p0 = parent_buffer->my_line.p1();
        else
            p0 = parent_buffer->my_line.p2();
    }

    //crea e alloca l'oggetto stick associato
    line_buffer      = QLineF(p0,p0); // all'inizio la linea ha lunghezza zero
    StickData *stk  = new StickData();
    stk->my_line     = line_buffer;
    //assegna l'ordine di profondità: offset frazionario crescente per ogni stick della figura,
    //così i più recenti rendono sopra i precedenti (con /100 intero l'offset era sempre 0)
    stk->z = base_z+stick_list.count()/100.0;
    stick_buffer     = stk;
    current_stick    = stk;
    // seè il primo stick ad essere disegnato
    if(this->master_stick == nullptr){
        master_stick = current_stick;
        master_stick->parent = nullptr;
    }
    draw_count       = 1; // segnala che un disegno è in atto
    stick_buffer->pen = pen;
    stick_buffer->brush = brush;
}
// aggiorna uno stick il cui disegno è già avviato
void StickFigure::PreviewDrawing(QPointF *point)
{
    SetLineFromPoint(point);
    if(stick_buffer->view)
        stick_buffer->view->Refresh(1);
    if(stick_buffer->IsImageType() ||
            stick_buffer->stick_type == StickData::RECT||
            (stick_buffer->stick_type == StickData::TRAPEZOID)||
            (stick_buffer->stick_type == StickData::CIRCLE)||
            (stick_buffer->stick_type == StickData::TAPER)||
            (stick_buffer->stick_type == StickData::POLYGON)||
            (stick_buffer->stick_type == StickData::MULTILINE)||
            (stick_buffer->stick_type == StickData::TEXT)||
            (stick_buffer->stick_type == StickData::VECTOR)){
        stick_buffer->img_angle= -atan2(stick_buffer->my_line.dx(),stick_buffer->my_line.dy())*180/M_PI;
    }
}
void StickFigure::Refresh(int mode)
{
    for(StickData* s:stick_list){
        if(s->view)
            s->view->Refresh(mode);
    }
}


void StickFigure::SetLineFromPoint(QPointF *point)
{
    p1              = *point;
    line_buffer      = QLineF(p0,p1);
    // lo stick si fonda sulla linea che connette starting point e endpoint
    stick_buffer->my_line = line_buffer;
}

void StickFigure::Highlight(bool setting)
{
    for(StickData* s:this->stick_list)
    {
        if(!s->view)
            continue;
        s->view->highlight = setting;

        if(!stick_list.isEmpty() && setting == false){
            s->view->selected = false;
        }
    }

}
void StickFigure::UpdateZ(float value){

    for(StickData* S : stick_list){
        float newVal =  S->z-base_z+value;
        if(newVal >MAXDEPTH)
            newVal = MAXDEPTH;
        else if(newVal<MINDEPTH)
            newVal = MINDEPTH;
        S->z = newVal;
        if(S->view)
            S->view->setZValue(S->z);
    }
    base_z = value;
}

void StickFigure::EndDrawing(QPointF *point)
{
    SetLineFromPoint(point);
    draw_count = 0;                  //segnala la fine
    stick_list.append(stick_buffer);  //disegno finito, aggiungilo alla lista
    // assegna l'elemento padre
    stick_buffer->parent = parent_buffer;
    if(stick_buffer->view)
        stick_buffer->view->Refresh(0);
    // INSERISCILO COME FIGLIO DI TUTTA LA GERARCHIA PRECEDENTE
    while(parent_buffer){
        parent_buffer->children.append(stick_buffer);
        if(selecting_origin || parent_buffer->stepchild){ // children of a stepchild is also a stepchild!
            stick_buffer->stepchild = true;
        }
        parent_buffer = parent_buffer->parent;
    }
    if(stick_buffer->IsImageType() && stick_buffer->view && stick_buffer->stick_img){
        stick_buffer->view->img_rect = CalcImgRect(stick_buffer->my_line,stick_buffer->stick_img->size());
    }
    scene->clearSelection();
    if(stick_buffer->view)
        stick_buffer->view->setSelected(true);
}
void StickFigure::CancelDrawing()
{
    scene->clearSelection();
    if(stick_buffer==master_stick){
        master_stick = nullptr;
        current_stick = nullptr;
    }
    else{
        current_stick = parent_buffer;
    }
    if(stick_buffer->view){
        FramePresenter::DetachView(stick_buffer,scene);
    }
    delete stick_buffer;
    line_buffer  = QLineF();
    draw_count   = 0;
    if(!stick_list.isEmpty() && current_stick){
        current_stick->view->selected = true; // qui current_stick era già sulla scena (non è quello appena scartato)
        current_stick->view->Refresh(0);
    }
}

//scegli come origine lo stick più vicino al mouse fra gli stick dello stickfigure
int StickFigure::SelectOrigin( QPointF * point)
{
    //seleziona lo stick più vicino
    int idx = SelectStick(point);
        //controlla quale estremità è la più vicina e aseconda di quale essa sia restituisci il punto
        if(MeasureDistanceFromLine(*point,stick_list[idx]->my_line) >
                QLineF(stick_list[idx]->my_line.p1(),*point).length())
        {
            // il p1 del masterstick è un eccezione e va considerata come possibile origine
            selecting_origin = true;
            idx = stick_list.indexOf(master_stick);

        }
        else{
            selecting_origin = false;
        }
     return idx;
}
float StickFigure::MeasureDistanceFromLine(QPointF p, QLineF l){
    float dist = QLineF(l.p2(),p).length();
    return dist;

}
/**
 * @details The frozen penalty applies to P2 handles only: a frozen master's origin still
 * drags the whole figure, so it competes at its real distance.
 */
int StickFigure::SelectStick( QPointF * point, float frozen_penalty)
{
    int idx         = 0;
    float  minDist  = 0;
    float currentDist = 0;
    int chosenIdx = stick_list.indexOf(master_stick);
    // start from the first stick's P2
    minDist = MeasureDistanceFromLine(*point,stick_list[0]->my_line)
            + (stick_list[0]->frozen ? frozen_penalty : 0);
    while(idx< stick_list.length())
    {
        // distance from the current stick's P2 handle
        currentDist = MeasureDistanceFromLine(*point,stick_list[idx]->my_line)
                + (stick_list[idx]->frozen ? frozen_penalty : 0);
        // se la distanza è più bassa di quella minima registrata dal luogo del mouse
        if(currentDist<= minDist)
        {

            minDist         = currentDist;
            chosenIdx       = idx;
            selecting_origin = false;
        }
        if(stick_list[idx] == master_stick){
            currentDist =QLineF(stick_list[idx]->my_line.p1(),*point).length();
            if(currentDist<= minDist)
            {

                minDist         = currentDist;
                chosenIdx       = idx;
                selecting_origin = true;
            }
        }
        idx++;
    }
    return chosenIdx;
}
// delete selected stick and all its children, if this is the master stick delete everything
void StickFigure::DeleteStick(int idx)
{
    StickData *selectedStick = stick_list[idx];
    // se lo stick (o uno dei suoi figli, che stanno per essere cancellati con lui) fa
    // parte di una catena IK, l'intera catena va sciolta ORA: ClearIkChain() cammina
    // sui puntatori parent, quindi deve girare prima che qualunque albero venga toccato
    // sotto. Una StickData* può comparire più volte fra selectedStick e i suoi figli
    // appiattiti; QSet tiene la deduplica gratis.
    {
        QSet<StickData*> chains_to_clear;
        StickData *start = IkChainStart(selectedStick);
        if(start != nullptr)
            chains_to_clear.insert(start);
        for(StickData *child : selectedStick->children){
            start = IkChainStart(child);
            if(start != nullptr)
                chains_to_clear.insert(start);
        }
        for(StickData *start_to_clear : chains_to_clear)
            ClearIkChain(start_to_clear);
    }
    if(selectedStick->view){
        FramePresenter::DetachView(selectedStick,scene);
    }
    if(selectedStick == master_stick)
        this->master_stick = nullptr;
    //per ogni figlio dell'oggetto, rimuovi gli oggetti dalla scena e cancellali
    for(StickData * s : selectedStick->children){
        int childIndex          = stick_list.indexOf(s);
        // la children list flattened può contenere duplicati o voci spurie (i percorsi di
        // merge appendono liste intere): un indexOf a -1 qui indicizzava stick_list fuori
        // dai limiti e faceva un removeAt(-1); la voce già processata va solo saltata
        if(childIndex < 0)
            continue;
        StickData *childStick   = stick_list[childIndex];
        if(childStick->view)
            FramePresenter::DetachView(childStick,scene);
        stick_list.removeAt(childIndex);
        StickData * parent      = selectedStick->parent;
        // rimuovi a ritroso ciascuno stick figlio di quello selezionato dalle listte figli di tutti gli altri sitck presenti genitori di esso
        while(parent != nullptr )
        {
            int removefromparentIdx = parent->children.indexOf(childStick);
            if(removefromparentIdx >= 0) // una gerarchia children non pulita può non contenerlo: removeAt(-1) è UB
                parent->children.removeAt(removefromparentIdx);
            parent = parent->parent; // update parent pointer
        }
        delete childStick;
    }
    // epura lo stick dalla lista sticklist
    stick_list.removeAll(selectedStick);
    // rimuovi lo stick selezionato dalla lista dei suoi genitori
    StickData * parent = selectedStick->parent;
    while(parent != nullptr)
    {
        int removefromparentIdx = parent->children.indexOf(selectedStick);
        if(removefromparentIdx >= 0) // stessa difesa del ciclo figli qui sopra
            parent->children.removeAt(removefromparentIdx);
        parent                  = parent->parent;
    }
    delete selectedStick; // distruggi l'oggetto
    line_buffer = QLineF(); // svuota linebuffer

}
// i serializzatori della classe stick sono stati spostati in stickdata.cpp (Phase 1a),
// quelli a livello figura in stickfiguredata.cpp (Phase 2b): operano solo su dati puri.
// Qui restano i wrapper per i percorsi file .stck e le funzioni ponte vivo<->dati.

/**
 * @details Snapshot copy of a live figure into pure data: sticks are cloned
 * field-by-field and the tree pointers, master and current selection are remapped by
 * index. This replaces the serialize-to-QBuffer idiom for every in-memory copy (undo,
 * copy/paste, library) — no stream, no flags.
 */
StickFigureData *ExtractStickFigureData(const StickFigure &source_figure)
{
    StickFigureData *data = new StickFigureData();
    data->version = source_figure.version;
    data->name = source_figure.name;
    data->layer_options = source_figure.layer_options;
    data->variations.CopyFrom(source_figure.variations);
    for (StickData *live_stick : source_figure.stick_list)
        data->stick_list.append(live_stick->Clone());
    for (int i = 0; i < source_figure.stick_list.count(); i++) {
        StickData *live_stick = source_figure.stick_list[i];
        StickData *copied_stick = data->stick_list[i];
        int parent_index = source_figure.stick_list.indexOf(live_stick->parent);
        if (parent_index >= 0)
            copied_stick->parent = data->stick_list[parent_index];
        for (StickData *child : live_stick->children) {
            int child_index = source_figure.stick_list.indexOf(child);
            if (child_index >= 0)
                copied_stick->children.append(data->stick_list[child_index]);
        }
        // ik_start/ik_target: stessa tecnica di remapping per indice di parent/children,
        // niente a che fare con ik_start_idx/ik_target_idx (quelli sono scratch solo per
        // lo stream su file, vedi StickFigureData::operator<<)
        if (live_stick->ik_target != nullptr) {
            int target_index = source_figure.stick_list.indexOf(live_stick->ik_target);
            if (target_index >= 0)
                copied_stick->ik_target = data->stick_list[target_index];
        }
        if (live_stick->ik_start != nullptr) {
            int start_index = source_figure.stick_list.indexOf(live_stick->ik_start);
            if (start_index >= 0)
                copied_stick->ik_start = data->stick_list[start_index];
        }
    }
    int master_index = source_figure.stick_list.indexOf(source_figure.master_stick);
    if (master_index >= 0)
        data->master_stick = data->stick_list[master_index];
    int current_index = source_figure.stick_list.indexOf(source_figure.current_stick);
    if (current_index >= 0)
        data->current_stick = data->stick_list[current_index];
    return data;
}

/**
 * @details Rebuilds a live figure from data, replicating what the legacy operator>>
 * did in its flags-clear (live) configuration: fresh StickData hydrated via CopyFrom,
 * the tree rebuilt canonically by walking each stick's ancestor chain (children end up
 * in the flattened all-descendants form, exactly like a stream load), the master's
 * origin handle painted green (once it has a view), current_stick defaulting to the
 * first stick. Scene attach and icon rendering are explicit parameters instead of
 * global flags.
 */
void PopulateLiveStickFigure(StickFigure *target_figure, const StickFigureData &source_data,
                             bool attach_to_scene, bool update_icon)
{
    // difesa in profondità come nel vecchio operator>>: il target è di regola appena
    // costruito, ma un riuso non deve far trapelare gli stick precedenti
    qDeleteAll(target_figure->stick_list);
    target_figure->stick_list.clear();
    target_figure->master_stick = nullptr;
    target_figure->current_stick = nullptr;
    target_figure->version = source_data.version;
    target_figure->name = source_data.name;
    target_figure->layer_options = source_data.layer_options;
    target_figure->variations.CopyFrom(source_data.variations);
    for (StickData *source_stick : source_data.stick_list) {
        StickData *live_stick = source_stick->Clone();
        target_figure->stick_list.append(live_stick);
    }
    for (int i = 0; i < source_data.stick_list.count(); i++) {
        StickData *source_stick = source_data.stick_list[i];
        StickData *live_stick = target_figure->stick_list[i];
        if (source_stick->parent != nullptr) {
            // ricostruzione canonica: appendi lo stick a TUTTI i suoi antenati
            int parent_index = source_data.stick_list.indexOf(source_stick->parent);
            live_stick->parent = target_figure->stick_list[parent_index];
            StickData *ancestor = source_stick->parent;
            int ancestor_index = parent_index;
            while (true) {
                target_figure->stick_list[ancestor_index]->children.append(live_stick);
                if (ancestor->parent == nullptr)
                    break;
                ancestor_index = source_data.stick_list.indexOf(ancestor->parent);
                ancestor = ancestor->parent;
            }
        } else { // se stiamo considerando lo stickmaster
            live_stick->parent = nullptr;
            target_figure->master_stick = live_stick;
        }
        // ik_start/ik_target: stesso remapping per indice usato sopra per parent/children
        if (source_stick->ik_target != nullptr) {
            int target_index = source_data.stick_list.indexOf(source_stick->ik_target);
            if (target_index >= 0)
                live_stick->ik_target = target_figure->stick_list[target_index];
        }
        if (source_stick->ik_start != nullptr) {
            int start_index = source_data.stick_list.indexOf(source_stick->ik_start);
            if (start_index >= 0)
                live_stick->ik_start = target_figure->stick_list[start_index];
        }
        if (attach_to_scene){
            StickGraphicsItem *view = FramePresenter::AttachView(live_stick, target_figure->scene);
            if(live_stick == target_figure->master_stick){
                view->stick_handle[0]->setBrush(QBrush(Qt::green));
                view->stick_handle[0]->setZValue(101);
            }
        }
    }
    // ripristina la selezione: prima si azzerava sempre al primo stick, perdendo quanto
    // ExtractStickFigureData() aveva correttamente catturato (visibile su copia/incolla,
    // dove non c'è alcun vincolo di formato legacy a giustificarlo)
    int current_index = source_data.stick_list.indexOf(source_data.current_stick);
    if (current_index >= 0)
        target_figure->current_stick = target_figure->stick_list[current_index];
    else if (target_figure->stick_list.count() > 0)
        target_figure->current_stick = target_figure->stick_list[0];
    if (update_icon)
        target_figure->UpdateIcon();
}

/**
 * @details Wrapper kept for the .stck single-figure save path (SaveStickFigure):
 * extract to data, stream the data. Byte layout unchanged.
 */
QDataStream & operator<< (QDataStream& stream, const StickFigure& my_stick_figure){
    StickFigureData *data = ExtractStickFigureData(my_stick_figure);
    stream << *data;
    delete data;
    return stream;
}

// salva sul percorso impostato i dati serializzati dello stickfigure usando il datastream
void StickFigure::SaveStickFigure(QString name)
{

    QFile file(name);
    if(!file.open(QIODevice::WriteOnly))
        return;
    QDataStream out(&file);
    out << *this;
    file.close();
}
void StickFigure::UpdateBoundingRects(){
    for(StickData*s:stick_list){
        if(s->view)
            s->view->UpdateBr(0);
    }
}
// cloneStickFigure è stato eliminato (Phase 2b): i chiamanti passano da
// ExtractStickFigureData()/PopulateLiveStickFigure()
//this function join parent stick with its children
QList<StickData*> StickFigure::Weld(StickData* master){
    QList<StickData*> toWeld;
    if(stick_list.count()<= 1)
    {
        return toWeld;
    }
    //list of items to be deleted

    //populate the list with the immediate children of the selected stick
    for(StickData* s:master->children)
    {
        if(s->parent == master && !(s->stepchild && master==master_stick) ){
            toWeld.append(s);
        }
    }
    if(toWeld.isEmpty())
    {
        return toWeld;
    }
    // the master stick will now extend to the old extent of the welded element
    QPointF newP2(toWeld[0]->my_line.p2());
    master->my_line.setP2(newP2);
    if(master->stick_type == StickData::TAPER || master->stick_type == StickData::RECT || master->stick_type == StickData::TRAPEZOID)
    {
        master->img_angle= -atan2(master->my_line.dx(),master->my_line.dy())*180/M_PI;
    }
    for(StickData*s: toWeld)
    {
        //remove parentage of the welded sticks and put the new master in place
        for(StickData* c:s->children)
        {
            if(c->parent == s)
            {
                c->my_line.setP1(newP2); //also update children p1 position
                if(c->stick_type == StickData::TAPER || c->stick_type == StickData::RECT || c->stick_type == StickData::TRAPEZOID)
                {
                    c->img_angle= -atan2(c->my_line.dx(),c->my_line.dy())*180/M_PI;
                }
                c->parent = master;
            }
        }
        StickData* recursive = master;
        while(recursive!=nullptr)
        { //remove the deleted elements from the list of children of the hierarchy
            recursive->children.removeAll(s);
            recursive = recursive->parent;
        }
    }//delete and remove from scenevivi la vitas

    // --- IK: merge rules (spec). The children in toWeld vanish into `master`, which
    // inherits a role from the combined {master} ∪ toWeld with priority target > start >
    // chain. This must happen BEFORE the deletion, so no ik_start/ik_target pointer
    // is left dangling on a freed stick; SanitizeFigureIkChains() then dissolves the chain
    // if the merge made it degenerate (e.g. a start welded onto its own target). ---
    {
        StickData *incoming_target = nullptr, *incoming_start = nullptr;
        bool incoming_node = false;
        for(StickData *c : toWeld){
            if(c->IsIkTarget())
                incoming_target = c;
            else if(c->IsIkStart())
                incoming_start = c;
            else if(c->ik_role == StickData::IK_NODE)
                incoming_node = true;
        }
        bool master_is_target = master->IsIkTarget();
        if(master_is_target || incoming_target){
            // result: target. Takes polarity and start from the part that was the target.
            StickData *src = master_is_target ? master : incoming_target;
            qint32 polarity = src->ik_role;
            StickData *chain_start = src->ik_start;
            master->ik_role = polarity;
            master->ik_start = chain_start;
            master->ik_target = nullptr;
            if(chain_start) chain_start->ik_target = master;
        }
        else if(master->IsIkStart() || incoming_start){
            // result: start/beginning. Takes the target and the bend side from the part that was the start.
            StickData *src = master->IsIkStart() ? master : incoming_start;
            StickData *chain_target = src->ik_target;
            master->ik_role = src->ik_role;
            master->ik_target = chain_target;
            master->ik_start = nullptr;
            if(chain_target) chain_target->ik_start = master;
        }
        else if(master->ik_role == StickData::IK_NODE || incoming_node){
            master->ik_role = StickData::IK_NODE;
        }
    }

    for(StickData*s: toWeld)
    {
        stick_list.removeAll(s);
        if(s->view){
            FramePresenter::DetachView(s,scene);
        }
        delete s;
    }
    SanitizeFigureIkChains(this); // dissolves a chain the merge made degenerate
    Refresh(0);
    return toWeld;
}
// splits a stick in two parts: the original one keeps the parent role and the split-off one is inserted into the chain of children
StickData*  StickFigure::Chop(StickData* origin){
    // the end point was the original's, and the starting point is the center of the original
    QPointF oldP2 = origin->my_line.p2();
    QPointF newP2(0.5*(origin->my_line.p2().x()+origin->my_line.p1().x()),
                 0.5*(origin->my_line.p2().y()+origin->my_line.p1().y() ));
    origin->my_line.setP2(newP2);
    StickData* toAdd = new StickData();
    CloneStick(toAdd,origin);
    toAdd->my_line = QLineF(newP2,oldP2);
    toAdd->parent = origin;
    // if it is a master, consider only the direct children and not the stepchildren
    if(origin == master_stick){
        for(StickData*s: stick_list){
            if(!s->stepchild && s!=origin){
                toAdd->children.append(s);
                if(s->parent == origin){
                    s->parent = toAdd;
                }
            }
        }
    }
    else{
        toAdd->children = origin->children;
        for(StickData*s:origin->children)
           {
            if(s->parent==origin)
                s->parent = toAdd;
        }
    }
    // insert the added stick as a child along the parent chain
    StickData* recoursive = origin;
    while(recoursive != nullptr){
        recoursive->children.append(toAdd);
        recoursive = recoursive->parent;
    }
    FramePresenter::AttachView(toAdd,scene);
    stick_list.append(toAdd);

    // --- IK: split rules (spec). toAdd has already inherited ik_role from CloneStick
    // (CopyFrom copies ik_role but clears ik_start/ik_target). toAdd is the child (holds
    // the free end P2), origin the parent (holds the origin/anchor P1). ---
    switch(origin->ik_role){
    case StickData::IK_NODE:
        // both stay IK_NODE (toAdd already IK_NODE via CopyFrom); nodes hold no
        // pointers, and the chain stays connected because toAdd is inserted between origin
        // and its old children (target included, which stays a descendant of the start)
        break;
    case StickData::IK_TARGET_ON:
    case StickData::IK_TARGET_OFF:
    case StickData::IK_TARGET_INDEPENDENT:
    case StickData::IK_TARGET_INDEPENDENT_STOP:
        // the child inherits the target role (the P2 effector went to it), the
        // parent becomes an intermediate node
        toAdd->ik_start = origin->ik_start;
        if(origin->ik_start) origin->ik_start->ik_target = toAdd;
        origin->ik_role = StickData::IK_NODE;
        origin->ik_start = nullptr;
        break;
    case StickData::IK_START:
    case StickData::IK_START_REVERSED:
        // opposite: the parent stays the start/anchor (P1 unchanged, keeps ik_target),
        // the child becomes a node
        toAdd->ik_role = StickData::IK_NODE;
        toAdd->ik_target = nullptr;
        break;
    default:
        break;
    }
    SanitizeFigureIkChains(this); // safety net for leftover chains

    Refresh(0);
    return toAdd;
}

StickFigureData *LoadStickFigureData(const QString &name)
{
    file_load_error.clear();
    QFile file(name);
    if(!file.open(QIODevice::ReadOnly)){
        file_load_error = QCoreApplication::translate("FileVersion", "The file could not be opened.");
        return nullptr;
    }
    QDataStream in(&file);
    StickFigureData *data = new StickFigureData();
    in >> *data;
    file.close();
    if(!file_load_error.isEmpty()){
        delete data;
        return nullptr;
    }
    qDebug("load finished");
    return data;
}
// rotates the whole stickfigure
void StickFigure::RotateStickFigure(QPointF *coord, QList<StickGraphicsItem*> sticks, bool complete_rotation){
    // traslation-only
    if(current_stick == master_stick
            &&QLineF(*coord,master_stick->my_line.p1()).length()<QLineF(*coord,master_stick->my_line.p2()).length()){
       Traslate(-master_stick->my_line.p1().x()+coord->x(),-master_stick->my_line.p1().y()+coord->y());
       return;
    }
    // this records the angle between the mouse when it is first pressed and the master node of the stickfigure
    static float startingAngle = 0;
    //step 1 calcola l'angolo fra la posizione del mouse e il master node dello stickfigure
    QLineF connect;
    if(complete_rotation)
        connect = QLineF(master_stick->my_line.p1(),*coord); //crea la linea connettendo i punti
    else
        connect = QLineF(current_stick->my_line.p1(),*coord); //crea la linea connettendo i punti
    float angle = connect.angle(); //dicci l'angolo
    // se la rotazione è appena iniziata sbbass ail flag e registra lo starting angle in modo che il primo valore inviato sia 0
    if(start_stick_figure_rotation){
        start_stick_figure_rotation = false;
        startingAngle = angle;
    }
    // sottrai l'angolo di inizio, la prima iterazione da sempre 0 ovviamente
    angle -= startingAngle;
    for(StickGraphicsItem *s:sticks){

        s->Rotate(angle);
    }

}
void StickFigure::Scale(QPointF *coord){
    float scale = 0;
    static float startingDist = 0;
    static QPointF starting_point;
    if(start_stick_figure_scale){

        starting_point = *coord;
        startingDist = QLineF(starting_point,master_stick->my_line.p1()).length();
        if(startingDist<=1)
            return;
        start_stick_figure_scale = false;
    }
    //step 1 calcola la distanza tra la coordinata iniziale e quella corrente, se si allontana dal master stick ingrandisci, senno rimpicicolisci
    QLineF connect(master_stick->my_line.p1(),*coord); //crea la linea connettendo i punti
    float actualDistance = connect.length();
    scale = actualDistance/startingDist;
    for(StickData* s:stick_list){
        if(s->view)
            s->view->Scale(scale);
    }
}
void StickFigure::Traslate(qreal dx, qreal dy){
    for(StickData*s:stick_list){
        s->my_line.translate(dx,dy);
        if(s->view)
            s->view->Refresh(1);
    }
}
void MergeStickFigures(StickFigure* main_stick_figure, StickData* main_stick,StickFigure* to_join){
    QList<StickData*> matchIndexes;
    // first add an invisible branch that links the two
    StickData* linker = new StickData();
    linker->my_line = QLineF(main_stick->my_line.p2(),to_join->master_stick->my_line.p1());

    main_stick_figure->stick_list.append(linker);
    linker->parent = main_stick;

    linker->stick_type = StickData::LINE;
    linker->pen= Qt::NoPen;
    linker->is_linker = true;
    FramePresenter::AttachView(linker,main_stick_figure->scene);
    if(main_stick->stepchild)
        linker->stepchild = true;

    for(StickData* s: to_join->stick_list){
        StickData* toAdd = s->Clone();
        main_stick_figure->stick_list.append(toAdd);
        toAdd->stepchild = false;
        matchIndexes.append(toAdd);
        StickGraphicsItem *toAddView = FramePresenter::AttachView(toAdd,main_stick_figure->scene);

        toAddView->Refresh(0);
    }
    int i = 0;
    for(StickData* s: to_join->stick_list){

        StickData* toAdd = matchIndexes[i];
        if(main_stick->stepchild)
            toAdd->stepchild = true;
        if(s == to_join->master_stick){
            toAdd->parent = linker;

        }
        else if(s->stepchild && s->parent==to_join->master_stick)
        {

            toAdd->parent = linker;
        }
        else{
            toAdd->parent = matchIndexes[to_join->stick_list.indexOf(s->parent)];
        }
        for(StickData* c: s->children){

                toAdd->children.append(matchIndexes[to_join->stick_list.indexOf(c)]);
        }
        i++;
    }
    linker->children.append(matchIndexes[to_join->stick_list.indexOf(to_join->master_stick)]->children);
    linker->children.append(matchIndexes[to_join->stick_list.indexOf(to_join->master_stick)]);

    StickData * recursive;
    recursive = main_stick;
    while(1){
        if(recursive == nullptr)
            break;
        recursive->children.append(matchIndexes[to_join->stick_list.indexOf(to_join->master_stick)]->children);
        recursive->children.append(matchIndexes[to_join->stick_list.indexOf(to_join->master_stick)]);
        recursive->children.append(linker);
        recursive = recursive->parent;
    }
    QList<StickData*> stepChildToRemove;
    for(StickData* child:to_join->master_stick->children){
        // solo i figli DIRETTI del vecchio master vengono davvero riparentati a linker (vedi sopra
        // "s->stepchild && s->parent->IsMaster()"): un nipote stepchild più in profondità mantiene il
        // suo parent originale, quindi resta un discendente legittimo del master clonato e non va tolto
        if(child->stepchild && child->parent == to_join->master_stick)
            stepChildToRemove.append(matchIndexes[to_join->stick_list.indexOf(child)]);

    }
    for(StickData* child:stepChildToRemove){
         matchIndexes[to_join->stick_list.indexOf(to_join->master_stick)]->children.removeAll(child);
    }

    // --- IK: le catene di to_join sono ereditate dalla figura risultante (spec). I cloni
    // hanno già ik_role via Clone() ma ik_start/ik_target azzerati: rimappali sui cloni,
    // stessa tecnica per-indice usata sopra per parent/children (matchIndexes[i] è il
    // clone di to_join->stick_list[i]). Le catene di main_stick_figure non sono toccate. ---
    for(int mi = 0; mi < to_join->stick_list.count(); mi++){
        StickData *src = to_join->stick_list[mi];
        StickData *dst = matchIndexes[mi];
        if(src->ik_target){
            int ti = to_join->stick_list.indexOf(src->ik_target);
            if(ti >= 0) dst->ik_target = matchIndexes[ti];
        }
        if(src->ik_start){
            int si = to_join->stick_list.indexOf(src->ik_start);
            if(si >= 0) dst->ik_start = matchIndexes[si];
        }
    }
    SanitizeFigureIkChains(main_stick_figure);
}

/// @details Appends @p stick to the children list of every one of its ancestors: the
/// flattened all-descendants form the tree keeps (see PopulateLiveStickFigure()).
static void AppendToAncestors(StickData *stick)
{
    for(StickData *ancestor = stick->parent; ancestor != nullptr; ancestor = ancestor->parent)
        ancestor->children.append(stick);
}

/// @details The branch is the root plus its `children`, which already lists every descendant.
/// A master (the one stick with no parent) leaves out the stepchildren hanging from its P1 and
/// their chains: a chain is on the side of its stick hanging from the master, the same test
/// Weld() and MergeStickFigures() use. Clone() copies no tree pointer, so parent and the IK
/// links are remapped by index; an IK link leaving the branch stays null, and
/// GraftStickBranch()'s sanitize drops that chain.
StickFigureData *ExtractStickBranch(const StickData *root)
{
    StickFigureData *branch = new StickFigureData();
    QList<const StickData*> sources;
    sources.append(root);
    for(StickData *child : root->children){
        if(root->parent == nullptr){
            const StickData *first = child;
            while(first->parent != root)
                first = first->parent;
            if(first->stepchild)
                continue;
        }
        sources.append(child);
    }
    for(const StickData *source : sources)
        branch->stick_list.append(source->Clone());
    for(int i = 0; i < sources.count(); i++){
        StickData *copy = branch->stick_list[i];
        if(i > 0) // the root keeps no parent: it is the record's master
            copy->parent = branch->stick_list.value(sources.indexOf(sources[i]->parent));
        copy->ik_start = branch->stick_list.value(sources.indexOf(sources[i]->ik_start));
        copy->ik_target = branch->stick_list.value(sources.indexOf(sources[i]->ik_target));
    }
    for(StickData *copy : branch->stick_list)
        AppendToAncestors(copy);
    branch->master_stick = branch->stick_list.first();
    branch->current_stick = branch->master_stick;
    return branch;
}

/// @details Every pasted stick takes the side the root lands on, since a child of a stepchild is
/// a stepchild (EndDrawing()). At a stick's end that is the stick's own side. At its origin the
/// root sits where the stick does, so it takes the stick's side and hangs from the stick's parent;
/// a master has no parent, and its origin is where its stepchildren start (SelectOrigin()). A
/// branch never holds a master's stepchildren (ExtractStickBranch() leaves them out), so every
/// stick but the root hangs from its copied parent. Into an empty figure (no @p stick) the root
/// becomes the master, so nothing is a stepchild, and the branch stays where it was copied, since
/// there is no joint to move it to.
QList<StickData*> GraftStickBranch(StickFigure *figure, StickData *stick, const StickFigureData &branch,
                                   bool at_origin)
{
    QList<StickData*> pasted;
    const StickData *root = branch.master_stick;
    StickData *parent = stick == nullptr ? nullptr
            : (at_origin && stick->parent != nullptr) ? stick->parent : stick;
    const bool stepchild = stick != nullptr && (stick->stepchild || (at_origin && stick->parent == nullptr));
    QPointF shift;
    if(stick != nullptr)
        shift = (at_origin ? stick->my_line.p1() : stick->my_line.p2()) - root->my_line.p1();
    for(StickData *source : branch.stick_list){
        StickData *copy = source->Clone();
        copy->my_line.translate(shift);
        copy->stepchild = stepchild;
        pasted.append(copy);
    }
    for(int i = 0; i < pasted.count(); i++){
        const StickData *source = branch.stick_list[i];
        if(source == root)
            pasted[i]->parent = parent;
        else
            pasted[i]->parent = pasted.value(branch.stick_list.indexOf(source->parent), parent);
        pasted[i]->ik_start = pasted.value(branch.stick_list.indexOf(source->ik_start));
        pasted[i]->ik_target = pasted.value(branch.stick_list.indexOf(source->ik_target));
    }
    if(stick == nullptr)
        figure->master_stick = pasted.first();
    for(StickData *copy : pasted){
        AppendToAncestors(copy);
        figure->stick_list.append(copy);
        FramePresenter::AttachView(copy, figure->scene)->Refresh(0);
    }
    SanitizeFigureIkChains(figure); // a chain the copy cut in half goes back to IK_NONE
    return pasted;
}
// i genitori dello stick sono stepchild e invertono direzione fino al vecchio
// master stick che mantiene la stessa direzione
// la catena diretta diviene stepchild, vecchio master incluso
// mantiene le parentele e la direzione
// gli stepchild fratelli  rimangono stechild ma non cambiano direzione e mantengono la gerarchia
// gli stepchild zii diventano, per via dell'inversione
// diventano figli del figlio del vecchio genitore, per il resto mantengono la gerarchia
// i figli del nuovo master stick mantengono la gerarchia
// gli stick possono suddividersi in
//      Gerarchia sugli stick della catena che collega nuovo e vecchio master, da invertire in direzione, eccetto il vecchio master
//      Gerarchia sugli stick degli zii, che originano dalla catena genitoriale ma non ne fanno parte
//      Gerarchia sugli stick dei fratelli, che originano nello stesso punto del prossimo master
//      Figli del prossimo master che cambieranno il loro status da stepchild a non stepchild
void StickFigure::SetStepChildAsMaster(StickData* to_master){
    QList<StickData*> zii;
    QList<StickData*> catenaGenitori;
    QList<StickData*> fratelli;
    QList<StickData*> oldStepChild;
    QList<StickData*> oldDirectChain;
    QList<StickData*> newDirectChain;
    StickData* oldMaster = master_stick;
    StickData* oldParent = to_master->parent;
    QPointF p1Buf;
    QPointF p2Buf;

    // determina la catena genitoriale del nuovo masterstick
    newDirectChain = to_master->children;
    for(StickData* s: stick_list){
        // se condivide lo stesso genitore, non è lo stesso stick da fare master e condivideva lo stesso status (stepchild o non stepchild) è fratello
        if(s->parent == to_master->parent && s!=to_master && s->stepchild == to_master->stepchild){
                fratelli.append(s);
        }// se invece  contiene fra i suoi figli il nuovo master è nella catena genitoriale che dovrà essere invertita
        if(s->children.contains(to_master)){
            catenaGenitori.append(s);
        }
        if(s->stepchild){
            oldStepChild.append(s);
        }
        else{ // tutti i non stepchild di prima
            oldDirectChain.append(s);
        }
    }
    // gli zii, sono gli stick che emergono dalla vecchia catena genitoriale (figli di uno di essi)
    for(StickData* s: stick_list){
        if(catenaGenitori.contains(s->parent) && // il genitore di questo stick appartiene alla catena genitoriale vecchia
                s!=to_master && // non deve essere lo stick che renderemo amster
                 oldStepChild.contains(s) && // deve condividere lo stesso status di stepchild dello stick da rendere master
                !fratelli.contains(s)&& // non deve essere già stato messo nella lista dei fratelli
                !catenaGenitori.contains(s)){ // non deve far parte della catena genitoriale, deve essere un figlio di essa
            zii.append(s);
        }
    }
    // forma le catene dei fratelli, ovvero la gerarchia rimane la stessa, importala nel nuovo master
    for(StickData* s:fratelli){
        s->parent = to_master;
        to_master->children.append(s);
        to_master->children.append(s->children);
    }
    // inverti i genitori, prima mettili in una lista ordinata,
    // dove l'ultimo item sarà il vecchio genitore dello stick da e master
    // e il primo item sarà il vecchio master
    QList<StickData*> chainToInvert;
    StickData* recursive = to_master->parent;
    for(StickData*s:catenaGenitori){
       Q_UNUSED(s);
       chainToInvert.insert(0,recursive);
       if(recursive!= oldMaster)
        recursive = recursive->parent;
    }// ora dal genitore del prossimo master al primo figlio del vecchio master riassegna il parent
    for(StickData*s:chainToInvert){
       if(chainToInvert.indexOf(s)+1 == chainToInvert.length())
           break; // fermati al master
       s->parent = chainToInvert[chainToInvert.indexOf(s)+1]; // quello che era prima era il figlio diretto diviene il nuovo genitore
    }
    // il genitore del genitore del nuovo master, sarà il nuovo master stesso
    to_master->parent->parent = to_master;
    to_master->parent = nullptr; // il nuovo master non ha genitori
    // pulisci la gerarchia dellacatena dei genitori da invertire
    for(StickData* s: catenaGenitori){
        s->children.clear();
    }
    // nella catena da invertire scambia p1 con p2 e ricostruisci la lista dei figli
    for(StickData* s:catenaGenitori){
        if(s!=oldMaster){ // il vecchio master mantiene la stessa direzione di prima
            QList<QPointF> vertex_scene = CaptureVertexScenePositions(s); // vedi helper (Group D bug 2)
            p2Buf = s->my_line.p2();
            s->my_line.setP2(s->my_line.p1());
            s->my_line.setP1(p2Buf);
            if(s->stick_type == StickData::CIRCLE||s->stick_type == StickData::RECT || s->stick_type == StickData::TAPER || s->stick_type == StickData::TRAPEZOID){
                if(s->stick_type != StickData::CIRCLE && s->stick_type != StickData::IMAGE ){
                    float buf = s->img_h_scale;
                    s->img_h_scale = s->img_w_scale;
                    s->img_w_scale= buf;
                }

                s->img_angle = s->img_angle-180;
            }
            ReanchorVertexScenePositions(s, vertex_scene); // no-op sui tipi non-vertice
        }
        StickData* recursive = s->parent; // segna lo stick corrente come figlio di tutti i suoi genitori
        int n = 0;
        while(recursive != nullptr && recursive != oldMaster){
            recursive->children.append(s);
            recursive = recursive->parent;
            n++;
            if(n>stick_list.count()){
                qDebug("error while inverting");
                return;
            }
        }
    }
    // importa il vecchio albero genialogico diretto fra i figli della catena genitoriale del nuovo master inverita e aggiornata
    oldDirectChain.removeAll(oldMaster);
    // togli anche il resto della catena genitoriale stessa: senza questo ogni suo membro finisce per
    // elencare se stesso e i propri (ex) antenati come propri discendenti (voci auto-referenziali/cicliche
    // in children), dato che catenaGenitori è già interamente contenuta in oldDirectChain
    for(StickData* s: catenaGenitori){
        oldDirectChain.removeAll(s);
    }
    for(StickData* s:catenaGenitori){
        s->children.append(oldDirectChain);
    }
    // al vecchio master imposta come figli solo quelli che prima erano il suo albero genialogico diretto (non stepchild)
    oldMaster->children.clear();
    oldMaster->children = oldDirectChain;
    // importa il vecchio albero genialogico diretto fra i figli del nuovo master
    to_master->children.append(oldMaster->children);

    // aggiungi alla catena degli zii al ramo catena genitori invertita
    // ma ora che la catena è invertita, il genitore dello zio sarà quello che prima era il "nonno"
    for(StickData* s:zii){
            s->parent = s->parent->parent;
            StickData* recursive = s->parent;
            while(recursive){ // trasporta la nuova parentela a ritroso lungo la catena
                recursive->children.append(s);
                recursive->children.append(s->children);
                recursive = recursive->parent;

            }
    }
    // tutto è stepchild fuorchè i figli diretti del nuovo master
    for(StickData*s:stick_list){
        if(s==to_master || newDirectChain.contains(s)){
            s->stepchild = false;
        }
        else{
            s->stepchild = true;
        }
    }
    //riassegna il ruolo del master
    master_stick = to_master;

    Refresh(0);
}
// rendi uno stick, che non era uno stepchild, nuovo master dello stickfigure
// gli stick possono raggrupparsi in:
// Fratelli del nuovo master che ne condividevano il genitore
// appartenenti alla catena che collega il nuovo master col vecchio, la cui direzione va invertita
// stick che nascevano nella catena sopracitata ma che generavano gerarchie parallele
// stick che prima erano stepchild, la cui gerarchia verrà unita con la catena genitoriale una volta invertita
void StickFigure::SetDirectChainAsMaster(StickData* to_master){
    QList<StickData*> zii;
    QList<StickData*> catenaGenitori;
    QList<StickData*> fratelli;
    QList<StickData*> oldStepChild;
    StickData* oldMaster = master_stick;
    QPointF p2Buf;
    for(StickData* s: stick_list){
        // la catena genitoriale sono quegli stick che collegano il prossimo master al vecchio master (incluso)
        if(s->children.contains(to_master)){
            catenaGenitori.append(s);
        }
        // i fratelli sono gli stick che condividono la paternità col prossimo master
        else if(s->parent == to_master->parent && s!=to_master){
            if(!(s->parent == oldMaster && s->stepchild != to_master->stepchild))
                fratelli.append(s);
        }
    }
    for(StickData* s:stick_list){
        if(s->stepchild){
            oldStepChild.append(s);
            s->stepchild = false;
        }
    }
    // gli zii, sono stick che derivano dalla catena genitoriale prima calcolata ma non ne fanno parte, non devono essere stepchild
    for(StickData* s: stick_list){
        if(catenaGenitori.contains(s->parent) &&
                s!=to_master &&
                !catenaGenitori.contains(s) &&
                !fratelli.contains(s)&&
                !(oldStepChild.contains(s))){
            zii.append(s);
        }
    }
    // aggiorna lo status
    to_master->stepchild = false;

    // la catena genitoriale va invertita, incluso il vecchio master si scambiano p1 con p2
    // e il primo figlio di ciascuno stick diventa il genitore di quello che prima era suo genitore
    QList<StickData*> catenaDaInvertire;
    StickData* iterator = to_master->parent;
    for(StickData*s: catenaGenitori) {
        Q_UNUSED(s);
        catenaDaInvertire.insert(0,iterator);
        if(iterator != oldMaster)
            iterator = iterator->parent;
    }
    for(StickData*s: catenaGenitori) {
        QList<QPointF> vertex_scene = CaptureVertexScenePositions(s); // vedi helper (Group D bug 2)
        p2Buf = s->my_line.p2();
        s->my_line.setP2(s->my_line.p1());
        s->my_line.setP1(p2Buf);
        if( s->stick_type == StickData::CIRCLE||s->stick_type == StickData::RECT || s->stick_type == StickData::TAPER || s->stick_type == StickData::TRAPEZOID){
            s->img_angle = s->img_angle-180;
            if(s->stick_type != StickData::CIRCLE && s->stick_type != StickData::IMAGE ){
                float buf = s->img_h_scale;
                s->img_h_scale = s->img_w_scale;
                s->img_w_scale= buf;
            }

        }
        ReanchorVertexScenePositions(s, vertex_scene); // no-op sui tipi non-vertice
        // pulisci i figli dello stick, la catena va ricostruita
        s->children.clear(); // attenzione il master così si perde anch gli stepchild che non vengono ricostruiti al for successivo
    }
    to_master->parent->parent = to_master;
    for(StickData*s:catenaDaInvertire){
       if(catenaDaInvertire.indexOf(s)+1==catenaDaInvertire.length())
           break; // fermati al master
       s->parent = catenaDaInvertire[catenaDaInvertire.indexOf(s)+1]; // quello che era prima era il figlio diretto diviene il nuovo genitore
    }

    to_master->parent = nullptr;
    // ricostruisci le liste dei figli ora che la catena è stata invertita
    for(StickData*s: catenaGenitori) {
        StickData * recursive = s->parent;
        s->stepchild = true;
        if(oldStepChild.contains(s))
                oldStepChild.removeAll(s);
        int n = 0;
        while(recursive){ // trasporta verso le gerarchie più alte, che puntano al nuovo master lo stick corrente come figlio
            recursive->children.append(s);
            recursive = recursive->parent;
            n++;
            if(n>stick_list.count()){
                qDebug("error while inverting");
                return;
            }
        }
    }
    // i fratelli diventano stepchild ma la gerarchia non cambia
    for(StickData* s:fratelli){
        if(oldStepChild.contains(s))
                oldStepChild.removeAll(s);
        s->stepchild = true;
        if(s != oldMaster){
            for(StickData* c:s->children){
                if(oldStepChild.contains(c))
                        oldStepChild.removeAll(c);
                c->stepchild = true;

            }
            to_master->children.append(s->children);
        }
        to_master->children.append(s);
        s->parent = to_master;

    }
    // gli zii ereditano la gerarchia, ma il loro pdre diviene quello che prima era il padre del padre per via dell'inversione
    // della catena genitoriale
    for(StickData* s:zii){
        if(oldStepChild.contains(s))
                oldStepChild.removeAll(s);
        s->stepchild = true;
        StickData* recursive;
        s->parent = s->parent->parent; // occhio conseguenza dell'inversione della catena genitoriale
        recursive = s->parent;
        while(recursive){ // trasporta la gerarchia verso il nuovo master lungo la catena
            recursive->children.append(s->children);
            recursive->children.append(s);
            recursive = recursive->parent;
        }
        for(StickData* c:s->children){
            if(oldStepChild.contains(c))
                    oldStepChild.removeAll(c);
            c->stepchild = true;
        }
    }
    // quelli che prima erano stepchild, rimangono tali, ma con l'inversione della catena genitoriale,
    // la catena dei vecchi stepchild è contigua con la catena del vecchio master ora
    // trasporta la gerarchia a ritroso per quella strada verso il nuovo master partendo dal vecchio master
    for(StickData*s:oldStepChild){
        s->stepchild = true;
        StickData* recursive = oldMaster;
        while(recursive && !recursive->children.contains(s)){
            recursive->children.append(s);
            recursive = recursive->parent;
        }
    }
    to_master->stepchild = false;
    master_stick = to_master;
    Refresh(0);
}
// questo algoritmo serve a cambiare l'estremità in cui vi è il punto di origine di un master con un estremo libero
//  - lo stick master non cambia, ma p1 e p2 si scambiano tra loro
//  - quelli che prima erano stepchild diventano catena diretta
//  - altrimenti se vi era soloc atena diretta, origine verso l'esterno, spostaimo l'origine verso l'interno e tutto diventa stecphildren
void StickFigure::InvertMaster(StickData* to_master){
    QPointF p2Buf;

    // inverti p1 con p2 per cambiare la direzione
    QList<QPointF> vertex_scene = CaptureVertexScenePositions(to_master); // vedi helper (Group D bug 2)
    p2Buf = to_master->my_line.p2();
    to_master->my_line.setP2(to_master->my_line.p1());
    to_master->my_line.setP1(p2Buf);
    if(to_master->stick_type == StickData::RECT ||to_master->stick_type == StickData::CIRCLE|| to_master->stick_type == StickData::TAPER || to_master->stick_type == StickData::TRAPEZOID)
      {  to_master->img_angle = to_master->img_angle-180;
         if(to_master->stick_type != StickData::CIRCLE && to_master->stick_type != StickData::IMAGE ){
             float buf = to_master->img_h_scale;
             to_master->img_h_scale = to_master->img_w_scale;
             to_master->img_w_scale= buf;
         }

    }
    ReanchorVertexScenePositions(to_master, vertex_scene); // no-op sui tipi non-vertice
    // qui si capisce quale inversione occorre compiere,
    // si parte con l'estremo di origine senza stepchild
    // o si parte con un estremo di origine da cui partono stepchild?
    QList<StickData*> figli;
    QList<StickData*> figliastri;
    for(StickData*s:stick_list){
        if(s->parent == master_stick && s->stepchild){
            figliastri.append(s);
        }
        else if(s->parent == master_stick && !s->stepchild)
            figli.append(s);
    }
    // se avevamo solo stepchildren, allora l'inversione consiste nel rendere tutto catena diretta e l'origine si sposta verso l' esterno
    if(figli.isEmpty()){
        for(StickData*s: stick_list){
            s->stepchild = false;
        }
    }
    else{ // altrimenti l'origine si sposta verso l'interno, le catene dirette diventano stepchildren
        for(StickData*s: stick_list){
            s->stepchild = true;
        }
        to_master->stepchild = false;
    }
    // aggiorna lo status di master..ma non serve neanche
    master_stick = to_master;
    to_master->stepchild = false;
    Refresh(0);
}
// questo algoritmo semplificato rende master uno stick che correntemente è
// uno stepchild diretto del master attuale, in pratica
//  - La catena diretta dle master vecchio viene preservata, il nuovo master diventa genitore del master vecchio
//  - i fratelli del master vecchio acquisiscono come genitore il nuovo master e perdono lo status di stepchild
//  - il nuovo master acquisice stato di master, perde quello di stepchild,, il genitore diventa il nullptr
//      inoltre si invertono p1 e p2
void StickFigure::StepDownMaster(StickData* to_master){
    StickData* oldMaster = master_stick;

    for(StickData*s: stick_list){
        if(s->stepchild){
            oldMaster->children.removeAll(s);
        }
    }
    // tutti gli stick direttamente figli del vecchio master, se erano stepchild (quindi fratelli del vecchio master) cambiano parent
    // e perdono lo status id stepchild (anche i loro figli)
    for(StickData* s: stick_list){
        if(s->parent == oldMaster){
            if(s->stepchild && s!=to_master){
                s->stepchild = false;
                for(StickData* c:s->children){
                    c->stepchild = false;
                }
                s->parent = to_master;
            }
        }
    }
    oldMaster->parent = to_master;
    // inverti la direzione del nuovo master
    QList<QPointF> vertex_scene = CaptureVertexScenePositions(to_master); // vedi helper (Group D bug 2)
    QPointF p2Buf = to_master->my_line.p2();
    to_master->my_line.setP2(to_master->my_line.p1());
    to_master->my_line.setP1(p2Buf);
    if(to_master->stick_type == StickData::RECT ||to_master->stick_type == StickData::CIRCLE||to_master->stick_type == StickData::TAPER || to_master->stick_type == StickData::TRAPEZOID)
        if(to_master->stick_type != StickData::CIRCLE && to_master->stick_type != StickData::IMAGE ){
            float buf = to_master->img_h_scale;
            to_master->img_h_scale = to_master->img_w_scale;
            to_master->img_w_scale= buf;
        }
    ReanchorVertexScenePositions(to_master, vertex_scene); // no-op sui tipi non-vertice
    // il nuovo master ha come children tutti gli stick tranne se stesso
    to_master->children.clear();
    for(StickData* s: stick_list)
        to_master->children.append(s);
    to_master->children.removeAll(to_master);

    master_stick = to_master;
    to_master->stepchild = false;
    to_master->parent = nullptr;

    Refresh(0);
}
// sets new endpoint of the stick and traslates all its children
void StickFigure::Elongate(QPointF new_end_point, StickData* my_stick){
    if(!stick_list.contains(my_stick))
        return;
    float dx = new_end_point.x()-my_stick->my_line.p2().x();
    float dy = new_end_point.y()-my_stick->my_line.p2().y();
    my_stick->my_line.setP2(new_end_point);
    for(StickData*s: my_stick->children){
        if(!(my_stick==master_stick && s->stepchild)){
            s->my_line.translate(dx,dy);

        }
    }
    if(my_stick->IsImageType() || my_stick->stick_type  == StickData::RECT
            || my_stick->stick_type  == StickData::TRAPEZOID || my_stick->stick_type  == StickData::TAPER
            || my_stick->stick_type  == StickData::TEXT){ // il testo segue la direzione della spina
        my_stick->img_angle= -atan2(my_stick->my_line.dx(),my_stick->my_line.dy())*180/M_PI;
    }
    Refresh(0);

}
// seleziona quale algoritmo usare a seconda dello stick che deve diventare master
void StickFigure::SetMaster(StickData* to_master){
    QList<StickData*> figli;
    QList<StickData*> figliastri;
    // la maniglia del vecchio master torna rossa solo a cambio avvenuto: farlo qui, prima
    // del return anticipato più sotto, lasciava rosso il master che restava master
    StickData *old_master = master_stick;
    //prima, considerando il master, vedi quanti sick nascono dal suo punto di origine (figliastri) e quanti nascono dal suo estremo libero (figli)
    for(StickData*s:stick_list){
        if(s->parent == master_stick && s->stepchild){
            figliastri.append(s);
        }
        else if(s->parent == master_stick && !s->stepchild)
            figli.append(s);
    }
    // se siamo nella condizione di avere un estremo senza appendici e lo stick è già master, effettua una inversione
    if( to_master == master_stick && (figli.isEmpty() || figliastri.isEmpty())){
        InvertMaster(to_master);
    }
    // se lo stick era uno stepchild che nasce direttamente dall'origine, allora sposta tutta la gerarchia un passo verso il basso
    else if(figliastri.contains(to_master)){
        StepDownMaster(to_master);
    }
    else if(to_master == master_stick)
        return;
    else if(to_master->stepchild) // master scelto fa parte dei non stepchild
        SetStepChildAsMaster(to_master);
    else
        SetDirectChainAsMaster(to_master); // masterscelto fa parte dei vecchi stepchild
    if(old_master != master_stick && old_master->view){
        old_master->view->stick_handle[0]->setBrush(QBrush(Qt::red));
        old_master->view->stick_handle[0]->setZValue(100);
    }
    if(master_stick->view){
        master_stick->view->stick_handle[0]->setBrush(QBrush(Qt::green));
        master_stick->view->stick_handle[0]->setZValue(101);
    }
}
void SplitStickFigures(StickFigure* split, StickData* origin,StickFigure* branch){
    // crea una lista parallela con gli stick corrispondenti nella stickfigure originale
   QList<StickData*> matchingIndex;
   // clonare tutti gli stick figli dello stick selezionato
    matchingIndex.append(origin);
    StickData* toAdd = origin->Clone();
    branch->stick_list.append(toAdd);

    for(StickData* s: origin->children)
    {
        if(s->parent != origin->parent)
        {
            matchingIndex.append(s);
            toAdd = s->Clone();
            branch->stick_list.append(toAdd);
        }
    }

    branch->master_stick = branch->stick_list[matchingIndex.indexOf(origin)];
    // both resulting layers inherit the layer's variations (each snapshot is the whole tree as it
    // was, placed on the branch's own master when applied); a merge keeps the host's only
    branch->variations.CopyFrom(split->variations);

    int i = 0;
    // in un altro ciclo for, per ogni stick clonato aggiungere gli stessi parent e gli stessi children sfruttando l'indicizzazione
    for(StickData* s: branch->stick_list){
        int parent_idx = matchingIndex.indexOf(matchingIndex[i]->parent);
        if(matchingIndex[i]->parent != origin->parent && parent_idx != -1)
            s->parent = branch->stick_list[parent_idx];
        for(StickData*c: matchingIndex[i]->children){
            int childIdx = matchingIndex.indexOf(c);
            if(childIdx != -1) // c non fa parte del branch (es. voce spuria da una gerarchia children non pulita)
                s->children.append(branch->stick_list[childIdx]);
        }
        i++;
        StickGraphicsItem *view = FramePresenter::AttachView(s,split->scene);
        view->Refresh(0);
    }

    // --- IK: rimappa ik_start/ik_target sui cloni del branch, PRIMA che DeleteStick()
    // sotto ripulisca i puntatori sugli originali. matchingIndex[k] è l'originale,
    // branch->stick_list[k] il suo clone. Un endpoint fuori dal branch (catena che
    // attraversa il punto di split) resta non rimappato → SanitizeFigureIkChains() sotto
    // scioglierà quella catena in entrambe le figure: sul lato split ci pensa già
    // DeleteStick(origin) (cammina fino allo start ovunque sia), sul lato branch il
    // sanitize elimina i ruoli orfani. Le catene interamente nel sottoalbero spostato
    // vengono invece ereditate dal branch. (spec) ---
    for(int k = 0; k < matchingIndex.count(); k++){
        StickData *src = matchingIndex[k];
        StickData *dst = branch->stick_list[k];
        if(src->ik_target){
            int ti = matchingIndex.indexOf(src->ik_target);
            if(ti >= 0) dst->ik_target = branch->stick_list[ti];
        }
        if(src->ik_start){
            int si = matchingIndex.indexOf(src->ik_start);
            if(si >= 0) dst->ik_start = branch->stick_list[si];
        }
    }

    StickData* origin_parent = origin->parent;
    split->DeleteStick( split->stick_list.indexOf(origin));
    // un merge precedente puo' aver lasciato un linker invisibile (StickData::is_linker) come
    // genitore di origin: se questo split l'ha appena svuotato di tutti i suoi discendenti va
    // rimosso anche lui, altrimenti resta per sempre nella figura ospite con le sue maniglie
    // visibili (bug: la maniglia del master della figura appena scollegata resta attaccata
    // all'altra figura). Risale la catena in caso di merge concatenati.
    while(origin_parent && origin_parent->is_linker && origin_parent->children.isEmpty()){
        StickData* next = origin_parent->parent;
        split->DeleteStick(split->stick_list.indexOf(origin_parent));
        origin_parent = next;
    }
    // sciogli nel branch ogni ruolo IK orfano (catene che attraversavano lo split); il
    // lato split è già stato ripulito da DeleteStick(origin)
    SanitizeFigureIkChains(branch);
    SanitizeFigureIkChains(split);
}
float StickFigure::MinZ(){
    if(stick_list.isEmpty()){
        return 0;
    }
    float minVal = stick_list[0]->z;
    for(StickData*s:stick_list){
        if(s->z<minVal)
            minVal = s->z;
    }
    return minVal;
}
float StickFigure::MaxZ(){
    if(stick_list.isEmpty()){
        return 0;
    }
    float maxVal = stick_list[0]->z;
    for(StickData*s:stick_list){
        if(s->z>maxVal)
            maxVal = s->z;
    }
    return maxVal;
}
/**
 * @details Used by Chop() to duplicate a stick being split in two. Historically this
 * serialized to a QBuffer and deserialized back; since Phase 1a it is a plain deep
 * field copy via StickData::CopyFrom().
 */
void CloneStick(StickData* dest, StickData*src){
    dest->CopyFrom(*src);
}

// ---------------------------------------------------------------------------------
// IK (inverse kinematics): pure-model half. See StickFigure.h for the design notes —
// MyView (myview.cpp, DRAW_IK tool) owns hit-testing and undo; this is chain
// bookkeeping and the FABRIK solve itself.
// ---------------------------------------------------------------------------------

bool IsStickDescendantOf(const StickData *ancestor, const StickData *descendant)
{
    while(descendant != nullptr){
        if(descendant == ancestor)
            return true;
        descendant = descendant->parent;
    }
    return false;
}

/**
 * @details A chain's IK_START is always an ANCESTOR of every other member (the chain
 * is a straight ancestor line by construction — see MyView::FindIkTargetCandidate()),
 * so walking up via `parent` from any member (including the target) reaches it
 * directly; from the start itself the loop exits immediately.
 */
StickData *IkChainStart(StickData *stick)
{
    if(stick == nullptr || stick->ik_role == StickData::IK_NONE)
        return nullptr;
    StickData *current = stick;
    while(current != nullptr && !current->IsIkStart())
        current = current->parent;
    return current; // nullptr only if the tree is corrupt (a NODE/TARGET with no START above it)
}

bool StickIsInActiveIkChain(const StickData *stick)
{
    StickData *start = IkChainStart(const_cast<StickData*>(stick));
    if(start == nullptr || start->ik_target == nullptr)
        return false;
    return start->ik_target->ik_role == StickData::IK_TARGET_ON || start->ik_target->IsIkIndependent();
}

void CommitIkChain(StickData *chain_start, StickData *target)
{
    if(chain_start == nullptr || target == nullptr || chain_start == target)
        return;
    QList<StickData*> chain;
    StickData *current = target;
    while(current != nullptr && current != chain_start){
        chain.prepend(current);
        current = current->parent;
    }
    if(current != chain_start)
        return; // target non è un discendente di chain_start: il chiamante ha già validato, questo è solo difensivo
    chain.prepend(chain_start);

    for(int i = 1; i < chain.count() - 1; i++)
        chain[i]->ik_role = StickData::IK_NODE;
    target->ik_role = StickData::IK_TARGET_ON;
    chain_start->ik_target = target;
    target->ik_start = chain_start;
    // the chain keeps bending the way it was drawn (a straight one takes the positive side)
    chain_start->ik_role = IkBendSide(IkChainJoints(chain_start)) < 0
            ? StickData::IK_START_REVERSED : StickData::IK_START;
    for(StickData *s : chain)
        if(s->view) s->view->Refresh(0);
}

void ClearIkChain(StickData *chain_start)
{
    if(chain_start == nullptr || !chain_start->IsIkStart())
        return;
    StickData *target = chain_start->ik_target;
    if(target == nullptr)
        return;
    QList<StickData*> chain;
    StickData *current = target;
    while(current != nullptr && current != chain_start){
        chain.prepend(current);
        current = current->parent;
    }
    if(current != chain_start)
        return; // albero incoerente: non toccare nulla piuttosto che cancellare a metà
    chain.prepend(chain_start);

    for(StickData *s : chain){
        s->ik_role = StickData::IK_NONE;
        s->ik_start = nullptr;
        s->ik_target = nullptr;
        if(s->view) s->view->Refresh(0);
    }
}

/**
 * @details Moves `top` and its whole subtree (`children` holds every descendant) by `delta`.
 */
static void TranslateIkSubtree(StickData *top, const QPointF &delta)
{
    if(delta.isNull())
        return;
    top->my_line.translate(delta);
    if(top->view) top->view->Refresh(1);
    for(StickData *descendant : top->children){
        descendant->my_line.translate(delta);
        if(descendant->view) descendant->view->Refresh(1);
    }
}

/**
 * @details Translates the target and its subtree so the target's P1 lands on its parent's
 * P2, the joint a chain link shares with the next one (MyView::FindIkTargetCandidate()
 * validates that continuity at creation). No rotation: where the target would be after
 * rotations it skipped is not stored anywhere.
 */
static void SnapIkTargetToChain(StickData *target)
{
    if(target->parent != nullptr)
        TranslateIkSubtree(target, target->parent->my_line.p2() - target->my_line.p1());
}

/**
 * @details An independent target keeps only its free end (P2) in place: the whole chain,
 * target included, is solved toward it, so the target turns with its links. The solve stops
 * within 2 px, and that leftover would creep over a drag's many steps, so the target and its
 * subtree are then moved back onto the exact point: the leftover shows at the target's origin
 * instead (IkTargetGap()), which is also how far an unreachable end ends up detached.
 */
static void SolveIkChainToFixedEnd(StickData *target)
{
    const QPointF end = target->my_line.p2();
    SolveIkChain(target->ik_start, end);
    TranslateIkSubtree(target, end - target->my_line.p2());
}

void ToggleIkChain(StickData *target)
{
    if(target == nullptr)
        return;
    if(target->ik_role == StickData::IK_TARGET_ON)
        target->ik_role = StickData::IK_TARGET_OFF;
    else if(target->IsIkIndependent()){
        SnapIkTargetToChain(target); // turning the chain off ends the independence too
        target->ik_role = StickData::IK_TARGET_OFF;
    }
    else if(target->ik_role == StickData::IK_TARGET_OFF)
        target->ik_role = StickData::IK_TARGET_ON;
    else
        return;
    if(target->view) target->view->Refresh(0);
}

/**
 * @details The independence is a target role (IK_TARGET_INDEPENDENT), not a field, so
 * Weld()/Chop() pass it to the new chain end with the role and undo/variations/files
 * carry it without extra code.
 */
void SetIkTargetIndependent(StickData *target, bool independent)
{
    if(target == nullptr)
        return;
    if(independent && target->ik_role == StickData::IK_TARGET_ON)
        target->ik_role = StickData::IK_TARGET_INDEPENDENT;
    else if(!independent && target->IsIkIndependent()){
        target->ik_role = StickData::IK_TARGET_ON;
        SnapIkTargetToChain(target);
    }
    else
        return;
    if(target->view) target->view->Refresh(0);
}

/**
 * @details The distance between an independent target's origin and the free end of the
 * link before it: 0 while the chain reaches it, the detachment otherwise.
 */
static double IkTargetGap(const StickData *target)
{
    return target->parent != nullptr ? QLineF(target->parent->my_line.p2(), target->my_line.p1()).length() : 0;
}

/**
 * @details Like the independence, the mode is a target role (IK_TARGET_INDEPENDENT_STOP), so
 * Weld()/Chop()/undo/files carry it. RestoreIkPins() only blocks a move that takes the
 * target FURTHER away, so a stopping end that starts out detached would still let the master
 * move back toward it; re-attaching here keeps that case out of the user's way.
 */
void SetIkTargetStopsMoves(StickData *target, bool stop)
{
    if(target == nullptr || !target->IsIkIndependent() || target->ik_start == nullptr)
        return;
    const qint32 role = stop ? StickData::IK_TARGET_INDEPENDENT_STOP : StickData::IK_TARGET_INDEPENDENT;
    if(target->ik_role == role)
        return;
    target->ik_role = role;
    if(stop){
        SolveIkChainToFixedEnd(target);
        if(IkTargetGap(target) > 2.5) // SolveIkChain()'s tolerance plus rounding
            SnapIkTargetToChain(target);
    }
    if(target->view) target->view->Refresh(0);
}

/**
 * @details The side is a start role (IK_START_REVERSED), like the independence is a target
 * role. An active chain is re-solved in place, which is what turns it over: SolveIkChain()
 * mirrors a pose that bends the wrong way. An independent target keeps its free end exactly
 * where it is; an inactive chain only stores the side for when it is back on.
 */
void SetIkBendReversed(StickData *chain_start, bool reversed)
{
    if(chain_start == nullptr || !chain_start->IsIkStart() || chain_start->ik_target == nullptr)
        return;
    const qint32 role = reversed ? StickData::IK_START_REVERSED : StickData::IK_START;
    if(chain_start->ik_role == role)
        return;
    chain_start->ik_role = role;
    StickData *target = chain_start->ik_target;
    if(target->IsIkIndependent())
        SolveIkChainToFixedEnd(target);
    else if(target->ik_role == StickData::IK_TARGET_ON)
        SolveIkChain(chain_start, target->my_line.p2());
}

/**
 * @details Called before each mouse-move step of a drag: the poses it records are the
 * pinned ones, since RestoreIkPins() put them back after the previous step. Each stick is
 * recorded once, even under two independent targets (consecutive chains), and `moved`
 * itself never is, so a dragged independent target still moves.
 */
QList<IkPin> CaptureIkPins(const StickData *moved)
{
    QList<IkPin> pins;
    for(StickData *s : moved->children){
        for(const StickData *up = s; up != nullptr && up != moved; up = up->parent){
            if(up->IsIkIndependent()){
                pins.append({s, s->my_line, s->img_angle, s == up ? IkTargetGap(s) : 0.0});
                break;
            }
        }
    }
    return pins;
}

QList<IkPin> CaptureIkPose(StickData *top)
{
    QList<IkPin> pose;
    pose.append({top, top->my_line, top->img_angle});
    for(StickData *s : top->children)
        pose.append({s, s->my_line, s->img_angle});
    return pose;
}

void RestoreIkPose(const QList<IkPin> &pose)
{
    for(const IkPin &pin : pose){
        pin.stick->my_line = pin.line;
        pin.stick->img_angle = pin.img_angle;
        if(pin.stick->view) pin.stick->view->Refresh(1);
    }
}

/**
 * @details Every pose goes back first, then each chain is solved toward its target's free
 * end (SolveIkChainToFixedEnd()): that point stays exactly where it was put back, while the
 * target stick itself turns with the chain, which leaves the links more room to move.
 * A stopping target blocks the move only when it ends up further away than it was (beyond
 * the solver's 2 px tolerance), so a target that is already detached never freezes the
 * figure: a move back toward it still goes through.
 * ponytail: a chain nested under another chain's link is an off-chain branch of that
 * link, so the outer solve translates the inner pinned target; pin per solve order if
 * nested independent chains matter.
 */
bool RestoreIkPins(const QList<IkPin> &pins)
{
    RestoreIkPose(pins);
    bool blocked = false;
    for(const IkPin &pin : pins){
        StickData *s = pin.stick;
        if(!s->IsIkIndependent() || s->ik_start == nullptr)
            continue;
        SolveIkChainToFixedEnd(s);
        const double gap = IkTargetGap(s);
        if(s->ik_role == StickData::IK_TARGET_INDEPENDENT_STOP && gap > 2.5 && gap > pin.gap + 0.5)
            blocked = true;
    }
    return blocked;
}

void SanitizeFigureIkChains(StickFigure *figure)
{
    if(figure == nullptr)
        return;
    // 1) collect the members of every STRUCTURALLY valid chain
    QSet<StickData*> valid_members;
    for(StickData *start : figure->stick_list){
        if(!start->IsIkStart())
            continue;
        StickData *target = start->ik_target;
        bool ok = target != nullptr
                && target->IsIkTarget()
                && target->ik_start == start
                && target != start
                && IsStickDescendantOf(start, target); // start is a proper ancestor of target
        if(!ok)
            continue;
        // target->start path via parent: collects the members (start included)
        QList<StickData*> members;
        StickData *cur = target;
        while(cur != nullptr && cur != start){ members.append(cur); cur = cur->parent; }
        if(cur != start)
            continue; // broken path: invalid chain, mark nothing
        members.append(start);
        for(StickData *m : members)
            valid_members.insert(m);
    }
    // 2) every stick with an IK role that is NOT a member of a valid chain goes back to IK_NONE
    for(StickData *s : figure->stick_list){
        if(s->ik_role != StickData::IK_NONE && !valid_members.contains(s)){
            s->ik_role = StickData::IK_NONE;
            s->ik_start = nullptr;
            s->ik_target = nullptr;
            if(s->view) s->view->Refresh(0);
        }
    }
}

void SolveIkChain(StickData *chain_start, const QPointF &desired_target_pos)
{
    if(chain_start == nullptr || chain_start->ik_target == nullptr)
        return;
    StickData *target = chain_start->ik_target;

    // the start->target path is an unbroken line of ancestors by construction
    // (validated once by MyView::FindIkTargetCandidate() at creation); walking it again
    // here is cheap and guards against a later structural change (Weld/SetMaster/
    // Merge/Split know nothing about IK chains — see the note in stickdata.h) that
    // might have broken it: in that case the chain simply becomes inert
    QList<StickData*> chain;
    StickData *current = target;
    while(current != nullptr && current != chain_start){
        chain.prepend(current);
        current = current->parent;
    }
    if(current != chain_start)
        return;
    chain.prepend(chain_start);

    int n = chain.count();
    QVector<QPointF> joints(n + 1);
    QVector<double> lengths(n);
    for(int i = 0; i < n; i++){
        joints[i] = chain[i]->my_line.p1();
        lengths[i] = chain[i]->my_line.length();
    }
    joints[n] = chain[n-1]->my_line.p2();

    QPointF root = chain_start->my_line.p1(); // the anchor: never moves
    double total_length = 0;
    for(double len : lengths) total_length += len;

    // do not let the target move beyond the radius the chain can reach (spec);
    // this also covers the case of overlap at distance ~0 on the start handle: in
    // that case clamp_line has length ~0 and setLength(total_length) still stretches it
    // in an arbitrary but stable direction (no division by zero, QLineF internally
    // treats the angle of a zero-length line as 0)
    QPointF clamped_target = desired_target_pos;
    if(total_length > 1e-6){
        QLineF clamp_line(root, desired_target_pos);
        if(clamp_line.length() > total_length){
            clamp_line.setLength(total_length);
            clamped_target = clamp_line.p2();
        }
    }
    else{
        clamped_target = root; // degenerate chain (all segments have zero length)
    }

    const int MAX_ITERATIONS = 10;
    const double TOLERANCE = 2.0;

    // the side the chain bends to (IkBendSide() sign): the start role's, "Reverse bend" in the panel
    const double bend_sign = chain_start->ik_role == StickData::IK_START_REVERSED ? -1.0 : 1.0;
    // FABRIK keeps collinear joints collinear, so a chain lying straight along root->target
    // never bends to come closer: lean its inner joints toward its side first (each
    // iteration then multiplies the lean)
    if(n >= 2 && QLineF(root, clamped_target).length() < total_length - TOLERANCE){
        QVector<QPointF> toward_target = joints;
        toward_target[n] = clamped_target;
        if(qAbs(IkBendSide(toward_target)) < 0.5){
            const QLineF axis(root, clamped_target);
            const QPointF normal = axis.length() > 1e-9
                    ? QPointF(-axis.dy(), axis.dx()) / axis.length()   // the positive side
                    : QPointF(1, 0);
            const double lean = qMax(1.0, 0.01 * total_length);
            for(int i = 1; i < n; i++)
                joints[i] += normal * (lean * bend_sign);
        }
    }

    for(int iteration = 0; iteration < MAX_ITERATIONS; iteration++){
        joints[n] = clamped_target;

        // forward pass (target toward start): the technique exactly as specified —
        // swap P1/P2 so that QLineF::setLength() (which ALWAYS keeps P1 fixed) can
        // rescale relative to the FAR joint instead of the near one, then swap back
        for(int i = n - 1; i >= 0; i--){
            QLineF segment(joints[i], joints[i+1]);
            segment = QLineF(segment.p2(), segment.p1()); // 1) swap P1/P2
            // 2) P1 (ex P2) is already the updated far joint: no further assignment
            if(segment.length() < 1e-6){
                joints[i] = segment.p1(); // overlap: no direction to preserve
                continue;
            }
            segment.setLength(lengths[i]);                 // 3) rescale to original length
            segment = QLineF(segment.p2(), segment.p1());  // 4) swap back
            joints[i] = segment.p1();
        }

        // backward pass (start toward target): the root anchor is fixed, so P1 already plays
        // the role that QLineF::setLength() keeps fixed — no swap needed
        joints[0] = root;
        for(int i = 0; i < n; i++){
            QLineF segment(joints[i], joints[i+1]);
            if(segment.length() < 1e-6){
                joints[i+1] = joints[i];
                continue;
            }
            segment.setLength(lengths[i]);
            joints[i+1] = segment.p2();
        }

        if(QLineF(joints[n], clamped_target).length() <= TOLERANCE)
            break;
    }

    // keep the chain on its side: a pose bent the other way is mirrored across the
    // root->end line, which keeps every link's length and both ends where they are
    if(IkBendSide(joints) * bend_sign < 0){
        const QPointF axis = joints[n] - joints[0];
        const double axis_length_sq = axis.x() * axis.x() + axis.y() * axis.y(); // > 0: the side is not 0
        for(int i = 1; i < n; i++){
            const QPointF to_joint = joints[i] - joints[0];
            const QPointF along = axis * ((to_joint.x() * axis.x() + to_joint.y() * axis.y()) / axis_length_sq);
            joints[i] = joints[0] + 2 * along - to_joint;
        }
    }

    // apply the new geometry to the whole chain BEFORE touching any view: the IK
    // marker of chain_start reads ik_target->my_line, so it must see the target's
    // final position, not that of an intermediate joint not yet solved
    QVector<QPointF> old_p2(n), old_p1(n);
    for(int i = 0; i < n; i++){
        old_p2[i] = chain[i]->my_line.p2();
        old_p1[i] = chain[i]->my_line.p1();
    }
    for(int i = 0; i < n; i++){
        chain[i]->my_line = QLineF(joints[i], joints[i+1]);
        // "replace the rotation value without applying it" (spec): update
        // img_angle directly for the types that use it, NEVER through Rotate()/
        // Manipulate() — those cascade onto the children with rules incompatible with the
        // explicit positioning this solve is already doing
        if(chain[i]->IsImageType() || chain[i]->stick_type == StickData::RECT
                || chain[i]->stick_type == StickData::TRAPEZOID || chain[i]->stick_type == StickData::TAPER
                || chain[i]->stick_type == StickData::CIRCLE || chain[i]->stick_type == StickData::POLYGON
                || chain[i]->stick_type == StickData::MULTILINE
                || chain[i]->stick_type == StickData::VECTOR){
            chain[i]->img_angle = float(-atan2(chain[i]->my_line.dx(), chain[i]->my_line.dy())*180.0/M_PI);
        }
    }

    // branches off the chain: every DIRECT child of a link that does not continue the chain
    // (and its whole subtree, already flattened into children) rigidly follows the
    // movement of the joint it is anchored to — mirror of StickGraphicsItem::Manipulate().
    // A normal child is attached to the parent's free end (P2), a stepchild to its
    // origin (P1): always using the P2 delta moved the stepchildren of a link
    // (in particular the stepchildren of the master/start, whose P1 is FIXED) offsetting them from the
    // parent when the target was dragged — the master-as-IK_BEGINNING bug
    for(int i = 0; i < n; i++){
        QPointF p2_delta = chain[i]->my_line.p2() - old_p2[i];
        QPointF p1_delta = chain[i]->my_line.p1() - old_p1[i];
        StickData *next_in_chain = (i + 1 < n) ? chain[i+1] : nullptr;
        for(StickData *child : chain[i]->children){
            if(child->parent != chain[i] || child == next_in_chain)
                continue;
            // follow the REAL attachment point, not the stepchild flag: EndDrawing() inherits
            // stepchild=true to the whole subtree of a stepchild, so the
            // continuation of the chain AFTER the target (attached to its free end
            // P2) ended up stepchild=true and was moved by the P1 (origin) delta
            // -> it followed the PREVIOUS stick with an offset, only on stepchild chains
            // (Group D follow-up). I compare the child's P1 with the parent's old P2/P1
            // to tell which end it is really anchored to.
            QPointF delta = (QLineF(child->my_line.p1(), old_p2[i]).length()
                             <= QLineF(child->my_line.p1(), old_p1[i]).length())
                            ? p2_delta : p1_delta;
            if(delta.isNull())
                continue;
            child->my_line.translate(delta.x(), delta.y());
            if(child->view) child->view->Refresh(1);
            for(StickData *descendant : child->children){
                descendant->my_line.translate(delta.x(), delta.y());
                if(descendant->view) descendant->view->Refresh(1);
            }
        }
    }

    for(StickData *s : chain)
        if(s->view) s->view->Refresh(1);
}
