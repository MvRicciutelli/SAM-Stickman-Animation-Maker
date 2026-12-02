#include "mymainwindow.h"
#include "ui_mymainwindow.h"
#include "animation.h"
#include "QFileDialog"
#include "imageexport.h"
#include "sleeper.h"
#include  <QDir>
#include <QProcess>
#include <QFileInfo>
#include <animationoptions.h>
#include <ffmpegexport.h>
#include <QMessageBox>
#include <QDesktopServices>
#include <QCoreApplication>
#include <QUrl>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QActionGroup>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include "framedata.h"
#include "stkformat.h"
#include "uiItems.h"
#include "updatecheck.h"
#include "version.h"
extern QDir program_folder;
extern qint32 W;
extern qint32 H;
extern int FPS;
extern int auto_save_interval;
extern QGraphicsRectItem *my_rect;
extern Widget *my_widget;
extern QString FFMPEGPath;
extern QDir temp_render_folder;
extern QDir my_animations_folder;
extern QDir my_stick_figures_folder;
extern QDir my_video_export_folder;
extern int handle_size;
extern MySleeper *play;
int op_count = 0;
// flag sweep: render_flag (scritto dal thread di export ma mai letto da nessuno) e
// load_file (impostato attorno a LoadAnimation ma mai letto da nessuno) sono stati eliminati
QDir render_folder;
QString animation_path = "";
AnimationOptions* my_options = nullptr;
ImageExport *exporter = nullptr;
QString avi_export_folder;
QStringList ffmpeg_options;
/**
 * @details Builds the menu/window from the .ui file. `view` and `central_w` are wired up
 * by the startup code that creates this window (see DoConnections()), not here. The .ui
 * title carries no version: it is appended here from APP_VERSION, so it cannot go stale.
 * A headless window (driven by samctl, see controlserver.h) skips the update check.
 */
MyMainWindow::MyMainWindow(QWidget *parent, bool headless) :
    QMainWindow(parent),
    ui(new Ui::MyMainWindow)
{
    ui->setupUi(this);
    setWindowTitle(windowTitle() + " V" APP_VERSION);
#ifndef Q_OS_WIN
    // both are Windows-only: AVI runs the image2Avi.exe helper (not even in this build's
    // resources) and mp4 is encoded by Media Foundation (mfvideo.h). Video export goes
    // through the user's ffmpeg instead (FfmpegExport).
    ui->actionexport_as_AVI_file->setVisible(false);
    ui->actionExport_as_mp4->setVisible(false);
#endif
    if(!headless) // SAM --headless (samctl): nobody to answer a prompt
        CheckForUpdate(this); // in background: a prompt only if GitHub has a newer release
}


MyMainWindow::~MyMainWindow()
{
    delete ui;
}

/**
 * @details Saves the current figure alone to a file: native .stck
 * (StickFigure::SaveStickFigure()), Pivot .stk through StkFormat::ExportStk(), Stick Nodes
 * .nodes through StkFormat::ExportNodes(), or a self-contained *.samlib holding just this
 * one figure (MyView::SaveStickFigureAsLibrary(), so it can be dropped straight into
 * someone else's Libraries tab) — the selected filter (not the extension, which both Pivot
 * dialects share) picks the format. Export warnings about degraded features are shown once,
 * joined. No-op if the user cancels the dialog or there is no current figure.
 */
void MyMainWindow::on_actionsave_triggered()
{
    // una selezione multipla si esporta SOLO nella libreria nativa (spec): il salvataggio
    // su file singolo (.stck/.stk/.nodes) riguarda una figura sola
    if(view->MultiSelectionActive()){
        QMessageBox::information(this, tr("Multiple selection"),
                                 tr("A multiple selection can only be exported to the native library: use the Add To Library button, or reduce the selection to a single stickfigure."));
        return;
    }
    QString selected_filter;
    QString file_name = QFileDialog::getSaveFileName(this,tr("Save StickFigure"),
                       my_stick_figures_folder.path(),
                       "Stickfigure (*.stck);;Pivot 5 figure (*.stk);;Pivot 2 figure - Stick Nodes compatible (*.stk);;Stick Nodes figure (*.nodes);;SAM Library (*.samlib)",
                       &selected_filter);
    if(file_name.length()<=1 || !view->my_animation->CurrentFrame()->CurrentStickFigure())
        return;
    view->FlushDrawSession(); // a drawing being edited is saved as it is on screen; the session stays
    if(selected_filter.contains("SAM Library")){
        if(!file_name.endsWith(".samlib", Qt::CaseInsensitive))
            file_name += ".samlib";
        view->SaveStickFigureAsLibrary(file_name, view->my_animation->CurrentFrame()->CurrentStickFigure());
        return;
    }
    if(selected_filter.contains("Pivot") || selected_filter.contains("Stick Nodes figure")){
        bool nodes_format = selected_filter.contains("Stick Nodes figure");
        QString extension = nodes_format ? QStringLiteral(".nodes") : QStringLiteral(".stk");
        if(!file_name.endsWith(extension, Qt::CaseInsensitive))
            file_name += extension;
        QStringList export_warnings;
        QString export_error;
        StickFigureData *figure_data =
                ExtractStickFigureData(*view->my_animation->CurrentFrame()->CurrentStickFigure());
        bool exported;
        if(nodes_format){
            exported = StkFormat::ExportNodes(file_name, *figure_data,
                                              &export_warnings, &export_error);
        } else {
            StkFormat::StkVariant variant = selected_filter.contains("Pivot 2")
                    ? StkFormat::PIVOT2 : StkFormat::PIVOT5;
            exported = StkFormat::ExportStk(file_name, *figure_data, variant,
                                            &export_warnings, &export_error);
        }
        delete figure_data;
        if(!exported)
            QMessageBox::warning(this, tr("Export failed"), export_error);
        else if(!export_warnings.isEmpty())
            QMessageBox::information(this, tr("Export notes"), export_warnings.join("\n"));
        return;
    }
    view->my_animation->CurrentFrame()->CurrentStickFigure()->SaveStickFigure(file_name);
}

/**
 * @brief Shrinks freshly imported figures that do not fit the canvas.
 * @param figures the live figures just added by one import (several for a .piv)
 * @param canvas the canvas rectangle in scene coordinates
 * @details Foreign figures (.stk/.nodes/.piv) come in at their authored size, which can
 * exceed SAM's canvas. One uniform factor is computed from the union of all their drawn
 * bounds, so the figures of a .piv keep their relative layout; each figure is scaled
 * through the same path as the figure-scale spinbox (StickGraphicsItem::Scale() around
 * its master's origin), then moved so the group ends up centred on the canvas. Figures
 * that already fit are left untouched. Runs inside the import's undo step.
 */
static void FitImportedFigures(const QList<StickFigure*> &figures, const QRectF &canvas)
{
    QRectF bounds;
    for(StickFigure *figure : figures)
        for(StickData *s : figure->stick_list)
            if(s->view)
                bounds |= s->view->sceneBoundingRect();
    if(bounds.isEmpty())
        return;
    double factor = qMin(canvas.width() / bounds.width(), canvas.height() / bounds.height());
    if(factor >= 1.0)
        return;
    for(StickFigure *figure : figures){
        for(StickData *s : figure->stick_list){
            if(s->view){
                s->view->scale_buffer = s->my_line.length();
                s->view->width_buffer = s->pen.widthF();
            }
        }
        for(StickData *s : figure->stick_list)
            if(s->view)
                s->view->Scale(factor);
        // the master's origin stayed put: place it where a uniform scale about the
        // group's centre, landing on the canvas centre, would put it
        QPointF origin = figure->master_stick->my_line.p1();
        QPointF target = canvas.center() + (origin - bounds.center()) * factor;
        figure->Traslate(target.x() - origin.x(), target.y() - origin.y());
    }
}

/**
 * @brief Adds converted figures to the current frame, one new layer each, as one undo step.
 * @param view the canvas.
 * @param central the widget owning the layer list (Widget::AddStick()).
 * @param figures the records to copy in; the caller still owns them.
 * @return the live figures added.
 * @details Snapshots undo, then per figure: an empty layer (Widget::AddStick()), filled through
 * PopulateLiveStickFigure(), its sticks appended to the frame's z-order list, handles shown.
 */
static QList<StickFigure*> AddImportedLayers(MyView *view, Widget *central,
                                             const QList<StickFigureData*> &figures)
{
    view->StoreUndo();
    QList<StickFigure*> imported;
    for(StickFigureData *figure_data : figures){
        central->AddStick();
        PopulateLiveStickFigure(view->my_animation->CurrentFrame()->CurrentStickFigure(),
                                *figure_data, true, true);
        for(StickData*s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
            view->my_animation->CurrentFrame()->total_sticks.append(s);
        }
        view->AddHandles(view->my_animation->CurrentFrame()->CurrentStickFigure());
        imported.append(view->my_animation->CurrentFrame()->CurrentStickFigure());
    }
    return imported;
}

/**
 * @details Loads a figure into a fresh layer of the current frame: snapshots undo,
 * adds an empty figure (Widget::AddStick()), fills it from file, then registers its
 * sticks in the frame's total_sticks z-order list and shows their handles
 * (MyView::AddHandles()). Native .stck goes through LoadStickFigureData();
 * Pivot .stk (both dialects, auto-detected), the figures of a Pivot 4/5 .piv animation (one
 * layer per group of joined figures, all under one undo step) and Stick Nodes .nodes are converted by
 * StkFormat (a .nodemc movie clip through ImportMovieClip(), which can fill several frames)
 * and land through the same PopulateLiveStickFigure() bridge the .stck
 * path uses. Every file is read or converted BEFORE any UI mutation, so a corrupt file —
 * or a native one saved by a newer version than this build reads (reported by
 * MyView::ReportRejectedFile()) — leaves the animation untouched; conversion warnings
 * are shown once, joined.
 * A *.samlib is a different kind of file (a whole library, not one figure): it replaces
 * the open library buffer instead (MyView::LoadLibrary(), same as the Libraries tab's own
 * "Load library" button) and switches to the Libraries tab so the loaded entries are
 * immediately visible, rather than adding anything to the current frame.
 */
void MyMainWindow::on_actionload_triggered()
{

    QString file_name = QFileDialog::getOpenFileName(this,tr("Load StickFigure"),
                       my_stick_figures_folder.path(),
                       "All supported figures (*.stck *.stk *.piv *.nodes *.nodemc *.samlib *.marlib);;"
                       "Stickfigure (*.stck);;Pivot Animator figure (*.stk *.piv);;Stick Nodes figure (*.nodes *.nodemc);;SAM Library (*.samlib *.marlib);;All files (*)");
    if(!QFile::exists(file_name))
        return;
    QString suffix = QFileInfo(file_name).suffix().toLower();
    if(suffix == "nodemc"){
        ImportMovieClip(file_name);
        return;
    }
    if(suffix == "samlib" || suffix == "marlib"){ // .marlib: pre-rebrand extension, same format
        view->LoadLibrary(file_name);
        my_tab_widget->setCurrentWidget(library_tab);
        return;
    }
    if(suffix == "stk" || suffix == "nodes" || suffix == "piv"){
        QStringList import_warnings;
        QString import_error;
        // foreign coordinates are origin-relative: recenter onto the canvas
        QPointF canvas_center = my_rect ? my_rect->rect().center() : QPointF(W / 2.0, H / 2.0);
        QList<StickFigureData*> figures; // a .piv can hold several unjoined figures, one layer each
        if(suffix == "piv"){
            figures = StkFormat::ImportPiv(file_name, canvas_center, &import_warnings, &import_error);
        }else{
            StickFigureData *figure_data = (suffix == "stk")
                    ? StkFormat::ImportStk(file_name, canvas_center, &import_warnings, &import_error)
                    : StkFormat::ImportNodes(file_name, canvas_center, &import_warnings, &import_error);
            if(figure_data)
                figures.append(figure_data);
        }
        if(figures.isEmpty()){
            QMessageBox::warning(this, tr("Import failed"), import_error);
            return;
        }
        QList<StickFigure*> imported = AddImportedLayers(view, central_w, figures);
        qDeleteAll(figures);
        FitImportedFigures(imported, QRectF(0, 0, W, H));
        if(!import_warnings.isEmpty())
            QMessageBox::information(this, tr("Import notes"), import_warnings.join("\n"));
        return;
    }
    // the file is read BEFORE touching the animation and undo, as for the foreign formats
    // above: a refused file (unreadable, or saved by a newer version) must not leave an
    // empty layer and a useless undo step behind
    StickFigureData *native_data = LoadStickFigureData(file_name);
    if(!native_data){
        view->ReportRejectedFile(file_name);
        return;
    }
    view->StoreUndo();
    central_w->AddStick();
    PopulateLiveStickFigure(view->my_animation->CurrentFrame()->CurrentStickFigure(),
                            *native_data, true, true);
    delete native_data;
    view->ReportMissingTextFonts(); // font dei text stick assenti su questa macchina
    for(StickData*s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
        view->my_animation->CurrentFrame()->total_sticks.append(s);
    }
    view->AddHandles(view->my_animation->CurrentFrame()->CurrentStickFigure());
}

/**
 * @details The clip is read and built before anything changes, so a refused file leaves the
 * animation untouched. A clip with several frames or layers asks first:
 * - where the frames go: each clip frame in its own frame from the current one on (frames are
 *   appended where the animation runs out; the default), or, only when every clip frame has the
 *   same layers, all in the current frame with one figure variation per clip frame
 *   (StkFormat::NodemcLayersAsVariations());
 * - which layers: a checkable list, enabled only when the layers are the same in every frame
 *   (otherwise it shows the first frame's layers and every layer is imported).
 * Several frames are one undo step: the rebuilt block (each frame's own layers plus the clip's)
 * is inserted in front of the frames it replaces, which are then deleted, the two
 * FrameBatchUndoCommands in one macro. The clip comes fitted to the canvas already.
 */
void MyMainWindow::ImportMovieClip(const QString &file_name)
{
    StkFormat::NodemcClip clip;
    QStringList import_warnings;
    QString import_error;
    if(!StkFormat::ImportNodemc(file_name, QRectF(0, 0, W, H), &clip, &import_warnings, &import_error)){
        QMessageBox::warning(this, tr("Import failed"), import_error);
        return;
    }
    const int frame_count = clip.frames.count();
    QStringList layer_names = clip.layer_names;
    if(!clip.consistent)
        for(StickFigureData *figure : clip.frames.first())
            layer_names << figure->name;
    QList<int> layers;
    for(int i = 0; i < layer_names.count(); i++)
        layers << i;
    bool as_variations = false;
    if(frame_count > 1 || layer_names.count() > 1){
        QDialog dialog(this);
        dialog.setObjectName("nodemcImportDialog");
        dialog.setWindowTitle(tr("Import movie clip"));
        QVBoxLayout *layout = new QVBoxLayout(&dialog);
        QRadioButton *frames_radio = new QRadioButton(
                    tr("Each clip frame in its own frame, from the current one (frames are added when needed)"), &dialog);
        frames_radio->setObjectName("nodemcFramesRadio");
        QRadioButton *variations_radio = new QRadioButton(
                    tr("Everything in the current frame: each layer gets one variation per clip frame"), &dialog);
        variations_radio->setObjectName("nodemcVariationsRadio");
        frames_radio->setChecked(true);
        variations_radio->setEnabled(clip.consistent);
        if(!clip.consistent)
            variations_radio->setToolTip(tr("The clip's layers change between frames."));
        if(frame_count > 1){
            layout->addWidget(new QLabel(tr("The clip has %1 frames.").arg(frame_count), &dialog));
            layout->addWidget(frames_radio);
            layout->addWidget(variations_radio);
        }else{
            frames_radio->hide();
            variations_radio->hide();
        }
        layout->addWidget(new QLabel(clip.consistent ? tr("Layers to import:")
                                                     : tr("The clip's layers change between frames: every layer is imported."), &dialog));
        QListWidget *layer_list = new QListWidget(&dialog);
        layer_list->setObjectName("nodemcLayerList");
        for(const QString &name : layer_names){
            QListWidgetItem *item = new QListWidgetItem(name, layer_list);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
        }
        layer_list->setEnabled(clip.consistent);
        layout->addWidget(layer_list);
        QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(layer_list, &QListWidget::itemChanged, &dialog, [layer_list, buttons](){
            bool any = false;
            for(int i = 0; i < layer_list->count(); i++)
                any = any || layer_list->item(i)->checkState() == Qt::Checked;
            buttons->button(QDialogButtonBox::Ok)->setEnabled(any);
        });
        if(dialog.exec() != QDialog::Accepted)
            return;
        as_variations = frame_count > 1 && variations_radio->isChecked();
        if(clip.consistent){
            layers.clear();
            for(int i = 0; i < layer_list->count(); i++)
                if(layer_list->item(i)->checkState() == Qt::Checked)
                    layers << i;
        }
    }

    if(frame_count == 1 || as_variations){
        QList<StickFigureData*> figures;
        if(as_variations)
            figures = StkFormat::NodemcLayersAsVariations(clip, layers);
        else
            for(int i : layers)
                figures << clip.frames.first()[i]->Clone();
        AddImportedLayers(view, central_w, figures);
        qDeleteAll(figures);
    }else{
        if(view->draw_mode)
            view->ExitDrawMode(); // the frames are snapshotted: finalize the canvas first
        view->ExitVectorMode();
        Animation *animation = view->my_animation;
        view->UpdateFrameOrder(animation->current_frame);
        const int start = animation->frame_list.indexOf(animation->current_frame);
        const int replaced = qMin(frame_count, int(animation->frame_list.count()) - start);
        QList<FrameData*> block;
        for(int k = 0; k < frame_count; k++){
            FrameData *data = k < replaced ? ExtractFrameData(*animation->frame_list[start + k]) : new FrameData();
            const QList<StickFigureData*> &clip_layers = clip.frames[k];
            for(int i = 0; i < clip_layers.count(); i++)
                if(!clip.consistent || layers.contains(i))
                    AppendFigureToFrame(*data, clip_layers[i]->Clone());
            if(data->stick_figures.isEmpty()){
                // an empty clip frame landing on a new frame: a frame always keeps one layer
                StickFigureData *empty = new StickFigureData();
                empty->name = QStringLiteral("0");
                AppendFigureToFrame(*data, empty);
            }
            if(data->current_stick_figure == nullptr)
                data->current_stick_figure = data->stick_figures.first();
            block << data;
        }
        view->undo_stack.beginMacro(tr("Import movie clip"));
        view->InsertFrames(start, block); // the undo stack takes the snapshots over
        if(replaced > 0)
            view->DeleteFrames(start + frame_count, replaced);
        view->undo_stack.endMacro();
        view->MoveToFrame(animation->frame_list[start]);
    }
    if(!import_warnings.isEmpty())
        QMessageBox::information(this, tr("Import notes"), import_warnings.join("\n"));
}

/**
 * @details "Save As" for the whole animation (*.sam, Animation::SaveAnimation()).
 * On success it records the path in the global `animation_path` (so later "Save" and
 * autosave target it) and resets op_count. See the inline note on why animation_path is
 * only written when the user actually confirms a file.
 */
void MyMainWindow::on_actionsave_animation_triggered()
{
    QString file_name = QFileDialog::getSaveFileName(this,tr("Save Animation"),
                       my_animations_folder.path(), "SAM Animation (*.sam)");
    // animation_path va scritto solo qui dentro: se l'utente annulla la dialog, file_name e'
    // vuoto e non deve invalidare il path del file gia' aperto (rompe autosave e "Save")
    if(file_name.length()>1){
        animation_path = file_name;
        view->FlushDrawSession(); // a drawing being edited is saved as it is on screen; the session stays
        view->my_animation->SaveAnimation(file_name);
        op_count = 0;
    }
}

/**
 * @details Loads a whole .sam animation, replacing the current document: clears undo
 * (stale frames must not be restorable onto the new document), records the path, then
 * shows frame 0. A corrupt file can leave frame_list empty, so that is checked before
 * MoveToFrame().
 */
void MyMainWindow::on_actionload_animation_triggered()
{
    QString file_name = QFileDialog::getOpenFileName(this,tr("Load Animation"),
                       my_animations_folder.path(), "SAM Animation (*.sam *.mAnim)");
    // ClearUndo/animation_path vanno toccati solo se l'utente conferma un file valido: annullare
    // la dialog non deve cancellare la cronologia undo o il path dell'animazione corrente
    if(QFile::exists(file_name)){
        view->ExitDrawMode(); // caricare ricostruisce tutto: chiudi il disegno per non lasciare draw_target penzolante
        // il load è atomico: un file rifiutato (salvato da una versione più nuova, illeggibile)
        // lascia intatti animazione, undo e animation_path. Quest'ultimo soprattutto: con il path
        // già puntato al file rifiutato, autosave e "Save" lo sovrascriverebbero con
        // l'animazione ancora aperta
        if(!view->my_animation->LoadAnimation(file_name)){
            view->ReportRejectedFile(file_name);
            return;
        }
        animation_path = file_name;
        view->ClearUndo();
        view->ReportMissingTextFonts(); // font dei text stick assenti su questa macchina
        // Animation::operator>> gia' applica W/H/my_rect dal file caricato; se il file e'
        // corrotto puo' interrompersi lasciando frame_list vuota, quindi va controllata qui
        if(!view->my_animation->frame_list.isEmpty()){
            view->MoveToFrame(view->my_animation->frame_list[0]);
        }
        op_count = 0;
    }
}

/**
 * @details AVI export, step 1: asks for the output file, (re)creates the scratch render
 * folder, empties it, then renders the image sequence into it (ExportImageSequence with
 * option AVI). When the render thread finishes, ImageRenderOver() calls ExportAvi() to
 * encode those images.
 */
void MyMainWindow::on_actionexport_as_AVI_file_triggered()
{
    // generate folder for renderings
    avi_export_folder = QFileDialog::getSaveFileName(this,tr("Export animation as an avi file"),
                       my_video_export_folder.path(), "avi video file (*.avi)");
    QString path = program_folder.path()+"/render";
    render_folder = QDir(path);
    if(avi_export_folder.length() == 0)
        return;
    if(render_folder.exists()){
        qDebug("folder located");
    }
    else{
        qDebug("folder created");
        render_folder.mkpath(path);
    }
    render_folder.setPath(path);
    // per ogni frame crea una scena temporanea, popolala con cloni degli sticks del progetto,
    // renderizza la scena su una QImage tramite un painter e salva l'immagine nella cartella
    EmptyDirectory( path);
    QString full_path  = path+"/render.png";
    ExportImageSequence(full_path, AVI);

}
/**
 * @details Launches the bundled image2Avi.exe helper, feeding it the render folder,
 * output path, fps and geometry over stdin, then lets it run: the process frees itself
 * when it exits, like the ffmpeg one in ImageRenderOver(). It used to waitForFinished(),
 * whose 30 s default timeout was followed by a delete that KILLED the helper mid-file on
 * any animation that took longer to encode, freezing the UI until then.
 */
void MyMainWindow::ExportAvi(){
    // generate folder for renderings
    QString file_name = avi_export_folder;
    // apri il programma avi2Image, passagli i parametri per iniziale la conversione da immagini a file video
    // 1 in folder, 2 outfolder, 3 fps, 4 larghezza, 5 altezza, n immagini
    QProcess *p = new QProcess(this);
    QStringList param_list;
    param_list<<render_folder.path()
                    <<file_name
                    <<"24"
                    <<QString::number(W)
                    <<QString::number(H)
                    <<QString::number(view->my_animation->frame_list.count());
    // la path in cui si trova l'eseguibile di SAM
    QString exe_path = QCoreApplication::applicationDirPath();
    // estrai il file exporter di avi
    QFile::copy(":/image2Avi.exe",exe_path+"/image2Avi.exe");
    // eseguilo
    QObject::connect(p, &QProcess::finished, p, &QObject::deleteLater);
    p->start(exe_path+"/image2Avi.exe");
    if (!p->waitForStarted()){
        QMessageBox::warning(this,"Video export failed","image2Avi could not be run: "+p->errorString());
        delete p;
        return;
    }
    for(const QString &s: param_list){
        // la lunghezza la dà QByteArray: s.length() conta i caratteri UTF-16, non i byte, e
        // troncava ogni percorso con lettere accentate
        p->write(s.toUtf8());
        p->write("\n");
    }
}
/**
 * @details Spawns a background ImageExport thread that renders every frame to a numbered
 * PNG. Guards against a second concurrent export: the previous thread owns the global
 * `exporter` pointer, and overwriting it would orphan the running thread.
 */
void MyMainWindow::ExportImageSequence(QString path, int option, QString video_file, int video_fps){
    view->ExitDrawMode(); // finalizza il disegno prima di renderizzare i frame (canvas ritagliato, non quello di sessione)
    // evita di avviare un secondo export mentre uno precedente è ancora in corso: altrimenti
    // il puntatore globale exporter verrebbe sovrascritto e il thread precedente resterebbe orfano
    if(exporter && exporter->isRunning()){
        QMessageBox::information(this,"Export in progress","An export is already running, please wait for it to finish.");
        return;
    }
    exporter = new ImageExport(this,path,option,video_file,video_fps);
    QObject::connect(exporter,&ImageExport::ImageExportFinished,this,&MyMainWindow::ImageRenderOver);
    exporter->start();

}

/**
 * @details "Save" for the current animation: overwrites `animation_path` if one is set
 * (and resets op_count), otherwise falls back to the "Save As" dialog. Also the target
 * of AutoSave() and of the save-on-close prompt.
 */
void MyMainWindow::on_actionsave_animation_current_triggered()
{
    if(QFile::exists(animation_path)){
        view->FlushDrawSession(); // a drawing being edited is saved as it is on screen; the session stays
        view->my_animation->SaveAnimation(animation_path);
        op_count = 0;
    }
    else{
        on_actionsave_animation_triggered();
    }
}

/**
 * @details Discards the current document for a fresh one after a confirmation prompt:
 * clears undo, forgets `animation_path` (so a later "Save" can't silently overwrite the
 * old file with the empty animation), empties the model (Animation::ClearAnimation())
 * and adds one starter frame (Widget::AddFrame()).
 */
void MyMainWindow::on_actionNew_Blank_Animation_triggered()
{

    int ret  = QMessageBox::warning(this, tr("Warning"),
                                    tr("This will delete all frames int eh current workspace, this action cannot be undone.\n"
                                       "Do you want to proceed?"),
                                    QMessageBox::Yes | QMessageBox::No
                                    );
    if(ret == QMessageBox::Yes)
    {
        view->ExitDrawMode(); // svuotare l'animazione libera tutti i frame: chiudi prima il disegno
        // senza ClearUndo() l'undo buffer terrebbe frame della vecchia animazione applicabili
        // a questa nuova; senza azzerare animation_path, "Save" sovrascriverebbe silenziosamente
        // il vecchio file salvato con la nuova animazione vuota
        view->ClearUndo();
        animation_path.clear();
        view->my_animation->ClearAnimation();
        my_widget->AddFrame();
        op_count = 0;
    }
}
/**
 * @details Applies the values the AnimationOptions dialog collected (fps, geometry,
 * autosave interval) and rescales/repositions the scene via SizeChange().
 * The dialog is torn down with deleteLater() because this slot fires from the dialog's
 * own OK-button handler, so an immediate delete would free it mid-callstack.
 */
void MyMainWindow::GetAnimationParams(int option_val){
    FPS = my_options->fps;
    W   = my_options->width;
    H   = my_options->height;
    auto_save_interval = my_options->auto_save_interval; // before WriteJson(), or the old one is saved
    view->ExitDrawMode(); // SizeChange rescales/repositions every stick: close the drawing first
    view->SizeChange(option_val);
    my_widget->WriteJson();
    // deleteLater instead of delete: this slot is called from the OK button's click handler
    // of the same dialog, so deleting it right away would destroy the object while its call
    // stack is still active
    my_options->deleteLater();
}
/**
 * @details Opens the Settings dialog (handle size). Modal QDialog, so samctl's
 * `dialog`/`answer` reach it. On OK the value is applied, saved to config.json
 * (Widget::WriteJson()) and every stick view of every frame is refreshed, since the
 * bounding rects pad by handle_size and off-screen frames would otherwise keep stale ones.
 */
void MyMainWindow::on_actionSettings_triggered()
{
    QDialog dialog(this);
    dialog.setObjectName("settingsDialog");
    dialog.setWindowTitle(tr("Settings"));
    QSpinBox *handles = new QSpinBox(&dialog);
    handles->setObjectName("handlesSizeSpinBox");
    handles->setRange(Widget::MIN_HANDLE_SIZE, Widget::MAX_HANDLE_SIZE);
    handles->setValue(handle_size);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QFormLayout *form = new QFormLayout(&dialog);
    form->addRow(tr("Handles size"), handles);
    form->addRow(buttons);
    if(dialog.exec() != QDialog::Accepted || handles->value() == handle_size)
        return;
    handle_size = handles->value();
    my_widget->WriteJson();
    for(Frame *frame : view->my_animation->frame_list)
        for(StickData *s : frame->total_sticks)
            if(s->view)
                s->view->Refresh(0);
}
/**
 * @details Opens the Animation Options dialog (fps, size, autosave). Single
 * instance: an already-open dialog is just raised. WA_DeleteOnClose frees it if closed
 * without OK, and the destroyed hook nulls `my_options`; on OK it emits DialogOut, wired
 * to GetAnimationParams() which applies the values.
 */
void MyMainWindow::on_actionAnimation_Options_triggered()
{
    // if already open, bring it to the front instead of opening another (the pointer to the previous one would be lost)
    if(my_options){
        my_options->raise();
        my_options->activateWindow();
        return;
    }
    my_options = new AnimationOptions(nullptr,W,H,FPS,auto_save_interval);
    // without this, closing the window without pressing OK only hides it: it is never destroyed
    my_options->setAttribute(Qt::WA_DeleteOnClose);
    my_options->show();
    QObject::connect(my_options, &AnimationOptions::DialogOut,this, &MyMainWindow::GetAnimationParams);
    QObject::connect(my_options, &QObject::destroyed, this, [this](){ my_options = nullptr; });
}

/**
 * @details Entry point for video export: it only opens the dialog (ExportUsingFFMPEG()).
 * On Windows that is not gated on a valid FFMPEGPath - mp4 is encoded by Windows itself, and
 * locating an ffmpeg is a button inside the dialog. Outside Windows ExportUsingFFMPEG() asks
 * for an ffmpeg first.
 */
void MyMainWindow::on_actionExport_video_using_FFMPEG_triggered()
{
    // on Windows ffmpeg is not a condition for opening the window: mp4 is encoded by Windows
    // (mfvideo.h), and the formats that are ffmpeg's are enabled by the window's own
    // "Locate FFmpeg..." button, which is also the only way to change that path once set
    ExportUsingFFMPEG();
}

FfmpegExport* ffmpeg_dialog = nullptr;
/**
 * @details Opens the FFMPEG export options dialog (single instance: re-focuses the
 * existing one instead of leaking a second). On accept it emits ExportVideo, wired to
 * StartFFMPEGRender(). Outside Windows every format is ffmpeg's, so without one the user is
 * asked to install or locate it (PromptForFfmpeg()) and the dialog only opens once there is one.
 */
void MyMainWindow::ExportUsingFFMPEG(){
    // if it is already open, bring it to the front instead of opening another (the pointer to the first would be lost)
    if(ffmpeg_dialog){
        ffmpeg_dialog->raise();
        ffmpeg_dialog->activateWindow();
        return;
    }
#ifndef Q_OS_WIN
    if(!PromptForFfmpeg(this))
        return;
#endif
    ffmpeg_dialog = new FfmpegExport;
    ffmpeg_dialog->show();
    QObject::connect(ffmpeg_dialog, &FfmpegExport::ExportVideo,this, &MyMainWindow::StartFFMPEGRender);
    QObject::connect(ffmpeg_dialog, &FfmpegExport::ExportVideoMF,this, &MyMainWindow::StartMediaFoundationRender);
    QObject::connect(ffmpeg_dialog, &QObject::destroyed, this, [](){ ffmpeg_dialog = nullptr; });
}

/**
 * @details Accept slot of the ffmpeg dialog: stashes the chosen ffmpeg arguments in the
 * global `ffmpeg_options`, empties the render folder and exports the image sequence with
 * option FFMPEG — ImageRenderOver() then launches ffmpeg on the result once the render
 * thread is done.
 */
void MyMainWindow::StartFFMPEGRender(QStringList options){
    // per ogni frame crea una scena temporanea, popolala con cloni degli sticks del progetto,
    // renderizza la scena su una QImage tramite un painter e salva l'immagine nella cartella
    ffmpeg_options = options;
    EmptyDirectory( render_folder.path());
    ExportImageSequence(render_folder.path()+"/img.png", FFMPEG);
}

/**
 * @details Accept slot of the export dialog for the mp4 format: renders exactly the same
 * image sequence the ffmpeg path uses, but ImageExport::run() then encodes it with the
 * Windows H.264 encoder instead of launching a process (mfvideo.h) - so no ffmpeg, no
 * bundled codec and nothing to locate.
 */
void MyMainWindow::StartMediaFoundationRender(QString file, int fps){
    EmptyDirectory( render_folder.path());
    ExportImageSequence(render_folder.path()+"/img.png", MFVIDEO, file, fps);
}

/**
 * @details The direct mp4 menu entry, shaped after on_actionexport_as_AVI_file_triggered():
 * asks for the output file, (re)creates and empties the scratch render folder, then renders
 * the image sequence into it with option MFVIDEO. The encoding happens in ImageExport::run()
 * as soon as the frames exist (mfvideo.h), so unlike the AVI and ffmpeg entries nothing
 * further is dispatched from ImageRenderOver(). It uses the animation's own FPS - there is
 * no dialog here in which to dial a different one.
 */
void MyMainWindow::on_actionExport_as_mp4_triggered()
{
    QString file_name = QFileDialog::getSaveFileName(this,tr("Export animation as an mp4 h264 video"),
                       my_video_export_folder.path(), "Mp4 video (*.mp4)");
    if(file_name.length() == 0)
        return;
    QString path = program_folder.path()+"/render";
    render_folder = QDir(path);
    if(!render_folder.exists())
        render_folder.mkpath(path);
    render_folder.setPath(path);
    // per ogni frame renderizza la scena su una QImage e salvala nella cartella; poi il
    // thread di export encoda quelle immagini con l'encoder H.264 di Windows
    EmptyDirectory( path);
    ExportImageSequence(path+"/img.png", MFVIDEO, file_name, FPS);
}

/**
 * @details Bound to view->AutoSaveTrigger (see DoConnections()): saves to the current
 * animation path via the "Save current" slot. Only actually writes if a path exists.
 * Skipped during a draw session: op_count keeps counting, so the first trigger after it saves.
 */
void MyMainWindow::AutoSave()
{
    if(view->draw_mode)
        return;
    on_actionsave_animation_current_triggered();
}

// se questa funzione è stata chiamata per l'auto render avi, chiama una funzione che apra il processo
// stessa cosa se originariamente l'esportazione delle immagini dovrà invece essere usata da ffmpeg
/**
 * @details Called when the ImageExport thread finishes. Frees the exporter and nulls
 * the global pointer BEFORE dispatching, since ExportImageSequence()'s in-progress
 * guard reads it. Then hands the rendered sequence to the AVI helper or to ffmpeg - the
 * mp4 path has already encoded itself on the render thread, so all that is left there is
 * reporting a failure.
 */
void MyMainWindow::ImageRenderOver(int option){
    // il segnale è queued: può essere consegnato prima che run() sia davvero tornata, e
    // distruggere un QThread ancora in esecuzione è UB — wait() chiude quella finestra
    exporter->wait();
    const QString video_error = exporter->video_error; // l'exporter sta per essere distrutto
    delete exporter;
    // azzeralo subito: la guardia in ExportImageSequence legge questo puntatore, e dopo la delete sarebbe pendente
    exporter = nullptr;
    switch(option){
    case NONE:

        break;
    case AVI:
        ExportAvi();
        break;
    case MFVIDEO:
        // l'encoding e' gia' avvenuto sul thread di render (ImageExport::run())
        if(!video_error.isEmpty())
            QMessageBox::warning(this,"Video export failed",video_error);
        break;
    case FFMPEG:{
        QProcess *p = new QProcess(this);
        // cancella il processo solo quando ha finito, non subito dopo start(): altrimenti il
        // deleteLater() precedente distruggeva p mentre ffmpeg stava ancora incodificando il video.
        // Riporta anche l'errore: senza questo un codec assente o un file non scrivibile
        // facevano fallire l'export senza un messaggio
        QObject::connect(p, &QProcess::finished, this, [this,p](int code, QProcess::ExitStatus){
            if(code != 0)
                QMessageBox::warning(this,"Video export failed",
                                     QString::fromLocal8Bit(p->readAllStandardError()).right(1500));
            p->deleteLater();
        });
        QObject::connect(p, &QProcess::errorOccurred, this, [this,p](QProcess::ProcessError){
            QMessageBox::warning(this,"Video export failed","ffmpeg could not be run: "+p->errorString());
            p->deleteLater();
        });
        p->start(ResolveFfmpeg(),ffmpeg_options);
        break;
    }
    }
}


/**
 * @details Plain image-sequence export (option NONE): renders each frame to a numbered
 * PNG at the chosen path and stops there — no encoder step in ImageRenderOver().
 */
void MyMainWindow::on_actionExport_as_image_sequence_triggered()
{

    QString file_name = QFileDialog::getSaveFileName(this,tr("Save animation as a sequence of images"),
                       my_video_export_folder.path(), "PNG Image (*.png)");
    if(file_name.length()>0)
        ExportImageSequence(file_name,NONE);
}
/**
 * @details Wires this window to `view`; called once at startup after `view` is created.
 * Currently just routes MyView::AutoSaveTrigger to AutoSave().
 */
void MyMainWindow::DoConnections(){
        QObject::connect(view, &MyView::AutoSaveTrigger,this, &MyMainWindow::AutoSave);
        // "Selection" menu, built in code (like the vertex/IK panels) instead of in the .ui:
        // Deselect / Select inverse, their pixel twins (shown only in a freehand's draw mode),
        // then the figure rubber band's shape as an exclusive Rectangle/Lasso pair writing
        // MyView::stickfig_lasso.
        QMenu *selection_menu = menuBar()->addMenu(tr("Selection"));
        selection_menu->setObjectName("menuSelection");
        selection_menu->addAction(tr("Deselect"), this, [this]{ view->ApplyBandSelection({}); })
            ->setObjectName("actionDeselect");
        selection_menu->addAction(tr("Select inverse"), this, [this]{ view->SelectInverse(); })
            ->setObjectName("actionSelectInverse");
        QAction *deselect_pixels = selection_menu->addAction(tr("Deselect pixels"), this,
                                                             [this]{ view->DiscardPixelSelection(); });
        QAction *invert_pixels = selection_menu->addAction(tr("Select inverse pixels"), this,
                                                           [this]{ view->InvertPixelSelection(); });
        // QInputDialog::getInt() is modal with OK/Cancel: nothing else can be clicked while it is open
        QAction *smooth_pixels = selection_menu->addAction(tr("Smooth selection..."), this, [this]{
            bool ok = false;
            const int width = QInputDialog::getInt(this, tr("Smooth selection"),
                                                   tr("Smoothing width (pixels):"), 2, 1, 200, 1, &ok);
            if(ok)
                view->SmoothPixelSelection(width);
        });
        QAction *grow_pixels = selection_menu->addAction(tr("Grow selection..."), this, [this]{
            bool ok = false;
            const int px = QInputDialog::getInt(this, tr("Grow selection"),
                                                tr("Grow by (pixels):"), 1, 1, 200, 1, &ok);
            if(ok)
                view->GrowPixelSelection(px);
        });
        QAction *shrink_pixels = selection_menu->addAction(tr("Shrink selection..."), this, [this]{
            bool ok = false;
            const int px = QInputDialog::getInt(this, tr("Shrink selection"),
                                                tr("Shrink by (pixels):"), 1, 1, 200, 1, &ok);
            if(ok)
                view->GrowPixelSelection(-px);
        });
        deselect_pixels->setObjectName("actionDeselectPixels");
        invert_pixels->setObjectName("actionSelectInversePixels");
        smooth_pixels->setObjectName("actionSmoothSelection");
        grow_pixels->setObjectName("actionGrowSelection");
        shrink_pixels->setObjectName("actionShrinkSelection");
        QObject::connect(selection_menu, &QMenu::aboutToShow, this,
                         [this, deselect_pixels, invert_pixels, smooth_pixels, grow_pixels, shrink_pixels]{
            deselect_pixels->setVisible(view->draw_mode);
            invert_pixels->setVisible(view->draw_mode);
            for(QAction *a : { smooth_pixels, grow_pixels, shrink_pixels }){
                a->setVisible(view->draw_mode);
                a->setEnabled(!view->draw_selection.isEmpty());
            }
        });
        selection_menu->addSeparator();
        QActionGroup *band_group = new QActionGroup(selection_menu);
        QAction *rect_action = selection_menu->addAction(tr("Rectangle selection"));
        QAction *lasso_action = selection_menu->addAction(tr("Lasso selection"));
        rect_action->setObjectName("actionRectangleSelection");
        lasso_action->setObjectName("actionLassoSelection");
        for(QAction *a : { rect_action, lasso_action }){
            a->setCheckable(true);
            band_group->addAction(a);
        }
        (view->stickfig_lasso ? lasso_action : rect_action)->setChecked(true);
        QObject::connect(lasso_action, &QAction::toggled, this, [this](bool on){ view->stickfig_lasso = on; });
}
/**
 * @details On close: first waits for any running export thread to finish (it is a child
 * of this window and would otherwise be destroyed mid-run), then, if there is unsaved
 * work (op_count>0), offers Save/Discard/Cancel — Cancel aborts the close via
 * event->ignore().
 */
void MyMainWindow::closeEvent(QCloseEvent *event)
{
    // se un export è ancora in corso, attendi che finisca prima di chiudere l'app: altrimenti
    // il thread (ora figlio di questa finestra) verrebbe distrutto mentre è ancora in esecuzione
    if(exporter && exporter->isRunning()){
        exporter->wait();
    }
    // idem per il thread che prepara l'anteprima: renderizza con font e paint engine che
    // QApplication smonta all'uscita
    if(play)
        play->WaitForPreview();
    if(op_count>0){
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Save", "There is unsaved progress in your work, do you want to save your changes?",
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (reply == QMessageBox::Save) {
            on_actionsave_animation_current_triggered();
            QMainWindow::closeEvent(event);

        }
        else if (reply == QMessageBox::Discard)
        {

        }
        else if(reply == QMessageBox::Cancel)
        {
            event->ignore();
            return;
        }

    }
    else
        QMainWindow::closeEvent(event);
}

/**
 * @details The manual is plain HTML so anyone can edit it and any browser shows it, pictures
 * included; it is read from disk, not compiled in, because a browser cannot open a qrc path.
 * Windows installs it in <app>/manual (build-installer.ps1), Linux and the AppImage in
 * <prefix>/share/sam/manual (SAM.pro). A debug build has neither and falls back to the source
 * tree's copy (SOURCE_MANUAL, empty in a release build).
 */
void MyMainWindow::on_actionUserManual_triggered()
{
    const QString app_dir = QCoreApplication::applicationDirPath();
    for(const QString &path : { app_dir + "/manual/index.html",
                                app_dir + "/../share/sam/manual/index.html",
                                QString(SOURCE_MANUAL) })
        if(QFile::exists(path)){
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            return;
        }
    QMessageBox::warning(this, "User manual", "The user manual is not installed next to the program ("
                         + QDir::toNativeSeparators(app_dir) + ").");
}

/**
 * @details Shows the About box: product identity, licensing, warranty disclaimer and
 * the author's channels. This dialog is also where the app discharges LGPLv3 section
 * 4(a)/4(c) for Qt — a combined work that displays copyright notices while running must
 * name the library, its copyright holder and where its license text can be found, which
 * is why the Qt paragraph is not optional decoration. NOTICE.md carries the same
 * statement for the source tree; "About Qt" next to this entry shows Qt's own box.
 */
void MyMainWindow::on_actionAbout_triggered()
{
    QMessageBox::about(this, "About SAM",
        "<b>SAM - Stickman Animation Maker " APP_VERSION "</b><br>"
        "Frame-by-frame stickfigure animation studio.<br><br>"

        "Draw and rig stick figures from segments, circles, tapers, polygons, text and "
        "images, pose them frame by frame with onion-skin reference and generated "
        "inbetweens, then export the result as an image sequence or as video "
        "through FFmpeg.<br><br>"

        "Designed and created by Matteo Vittorio Ricciutelli.<br>"
        "Copyright (C) 2026 Matteo Vittorio Ricciutelli. All rights reserved.<br><br>"

        "Distributed free of charge for any use, commercial included, under the "
        "PolyForm Strict License 1.0.0 with additional permissions. Animations you "
        "create with this program are your own and may be used commercially. "
        "Redistributing or modifying the program itself requires the author's written "
        "authorization, which you may request by email at "
        "matteoricciutelli(at)mail.com. The full terms, including that permission, "
        "are in the LICENSE file distributed with the program.<br><br>"

        "This program is provided \"as is\", without warranty or condition of any kind. "
        "The author accepts no liability for its use, for any works created with it, or "
        "for any loss of data.<br><br>"

        "Built with the Qt framework, Copyright (C) The Qt Company Ltd., used unmodified "
        "and dynamically linked under the GNU Lesser General Public License version 3. "
        "Copies of the LGPLv3 and the GPLv3 it refers to are supplied in the LICENSES "
        "folder, and you may replace the Qt libraries with your own build of them. "
        "Choose Help / About Qt to see the version in use.<br><br>"

        "The brushes and patterns installed with SAM are free third-party collections "
        "by Kenney, n4, K. M. Alexander, David Revoy and Camille Bissuel (Nylnook), "
        "under their own CC0 / CC BY licenses and not under SAM's. Choose "
        "Help / Third-party notices for the full credits and the other components."
        );
}

/**
 * @details NOTICE.md and the license texts it cites are compiled in rather than read from beside
 * the exe, so they are there in a development build too and cannot go missing from an install —
 * several of those licenses require their notice to travel with every binary copy. One tab per
 * text; a link in NOTICE.md to one of them switches to its tab, any other link opens the browser.
 */
void MyMainWindow::on_actionThirdPartyNotices_triggered()
{
    ShowNotices(0);
}

/// @details One dialog for the notices and the license, so the license text shown is the
/// compiled-in LICENSE file itself and cannot drift from it. The runtime-library tabs differ
/// per platform: each build shows the licenses of what it ships (MinGW on Windows, the
/// AppImage's system libraries elsewhere), matching resources/windows.qrc / linux.qrc.
void MyMainWindow::ShowNotices(int tab)
{
    auto read = [](const QString &path){
        QFile file(path);
        file.open(QIODevice::ReadOnly);
        return QString::fromUtf8(file.readAll());
    };
    QDialog dialog(this);
    dialog.setWindowTitle("Third-party notices");
    dialog.resize(820, 640);
    QVBoxLayout *col = new QVBoxLayout(&dialog);
    QTabWidget *tabs = new QTabWidget(&dialog);
    QTextBrowser *notice = new QTextBrowser(tabs);
    notice->setOpenLinks(false);
    notice->setMarkdown(read(":/NOTICE.md"));
    tabs->addTab(notice, "Notices");
    // only the texts of what this build ships: resources/windows.qrc or resources/linux.qrc
    const struct { const char *title; const char *file; } texts[] = {
        { "SAM license",           "LICENSE" },
        { "Qt components",         "LICENSES/Qt-third-party-notices.txt" },
#ifdef Q_OS_WIN
        { "winpthreads",           "LICENSES/winpthreads-COPYING.txt" },
        { "MinGW-w64 runtime",     "LICENSES/MinGW-w64-runtime-COPYING.txt" },
        { "GCC runtime exception", "LICENSES/GCC-RUNTIME-LIBRARY-EXCEPTION.txt" },
#else
        { "Linux libraries",       "LICENSES/Linux-bundled-libraries.txt" },
        { "LGPLv2.1",              "LICENSES/LGPLv2.1.txt" },
#endif
        { "LGPLv3",                "LICENSES/LGPLv3.txt" },
        { "GPLv3",                 "LICENSES/GPLv3.txt" } };
    for(const auto &text : texts){
        QPlainTextEdit *view = new QPlainTextEdit(read(QString(":/") + text.file), tabs);
        view->setReadOnly(true);
        view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        view->setProperty("file", text.file);
        tabs->addTab(view, text.title);
    }
    connect(notice, &QTextBrowser::anchorClicked, &dialog, [tabs](const QUrl &url){
        if(!url.isRelative()){
            QDesktopServices::openUrl(url);
            return;
        }
        for(int i = 1; i < tabs->count(); i++)
            if(tabs->widget(i)->property("file").toString() == url.path())
                tabs->setCurrentIndex(i);
    });
    tabs->setCurrentIndex(tab);
    col->addWidget(tabs);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    col->addWidget(buttons);
    dialog.exec();
}


/**
 * @details Qt's own about box: version, and the LGPLv3 notice Qt requires apps built
 * against it to make available. See NOTICE.md for the full statement (version linked,
 * source location, unmodified).
 */
void MyMainWindow::on_actionAboutQt_triggered()
{
    QMessageBox::aboutQt(this, "About Qt");
}

/**
 * @details Read-only: the terms are accepted once, on the installer's license page
 * (SAM.iss, LicenseFile), so there is nothing to accept or decline here.
 */
void MyMainWindow::on_actionTerms_and_Conditions_triggered()
{
    ShowNotices(1);
}
