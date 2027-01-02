#include "imageexport.h"
#include "avimjpeg.h"
#ifdef Q_OS_WIN
#include "mfvideo.h"
#endif
#include <frame.h>
#include <QImage>
#include <QPainter>
#include <QtMath>

extern qint32 W;
extern qint32 H;
extern QGraphicsRectItem* my_rect;

/// @details Playback (PREVIEW) holds every preview frame in memory until it ends. This is the
/// most bytes those frames may take together (1 GiB). The constructor lowers preview_scale
/// through PreviewBudgetScale() so the set fits. Tests lower it (PreviewStaysUnderItsBudget)
/// to force the scaled path.
// ponytail: fixed 1 GiB budget; derive it from the physical RAM if big machines report blurry playback
qint64 ImageExport::preview_budget = qint64(1) << 30;

/// @details Every preview frame is held in memory until playback ends, 4 bytes a pixel: the
/// whole set at full size is frames x w x h x 4 bytes (1.9 GiB for 240 frames of a 1080p canvas).
/// Scaling both sides by s scales that by s^2, hence the square root.
qreal ImageExport::PreviewBudgetScale(int frames, int w, int h, qint64 budget)
{
    const double full = double(frames) * w * h * 4;
    return full <= budget ? 1.0 : qSqrt(budget / full);
}

/**
 * @details Passing the base-class parent through is deliberate: without it the caller's
 * parent is dropped and Qt can't reap this thread when the parent dies. That is only
 * safe because MyMainWindow::closeEvent() waits for a running export to finish before
 * the window (this thread's parent) is destroyed.
 *
 * The snapshot is the reason this runs on the UI thread at all: nothing stops the user
 * from deleting a frame, undoing or dragging a stick while run() works, so run() must
 * never touch V->my_animation. Clone() is cheap here — the images inside are shared
 * copy-on-write, not copied (see CLAUDE.md "Images are shared"). The clones are never
 * attached to anything live, so wrapping them in render views steals no back-pointer.
 * Only frame_list[first_frame..last_frame] is snapshotted (clamped to the list), and AVI
 * renders at `scale` times the canvas size.
 */
ImageExport::ImageExport(QObject *parent, QString path, int option,
                         QString video_file, int video_fps, int jpeg_quality,
                         qreal scale, int first_frame, int last_frame)
    // the base constructor must be called explicitly, or the caller's parent is ignored and Qt
    // cannot clean this thread up when the parent dies (safe only because
    // MyMainWindow::closeEvent waits for the thread to finish before closing)
    : QThread(parent)
{
    export_path = path;
    render_option = option;
    this->video_file = video_file;
    this->video_fps = video_fps;
    this->jpeg_quality = jpeg_quality;
    canvas_rect = my_rect->rect();
    image_size = QSize(W, H);
    if(option == PREVIEW){
        // the preview is seen at the view's zoom: zoomed out, rendering it at canvas resolution
        // kept pixels in memory the screen never shows (8 MB per frame at 1080p). The
        // devicePixelRatio keeps it sharp on HiDPI screens.
        // ponytail: resolution fixed at start, zooming DURING playback makes it blurry
        preview_scale = qMin(1.0, qSqrt(qAbs(V->transform().determinant())) * V->devicePixelRatioF());
    }
    if(option == AVI) // RenderFrame() maps the canvas onto the whole image, whatever its size
        image_size = QSize(qMax(1, qRound(W * scale)), qMax(1, qRound(H * scale)));
    const QList<Frame*> &all = V->my_animation->frame_list;
    const int first = qBound(0, first_frame, all.count());
    const int last = (last_frame < 0) ? all.count() - 1 : qMin(last_frame, all.count() - 1);
    if(option == PREVIEW){
        // every frame stays in memory until playback ends: a long animation at full zoom took
        // gigabytes. Over the budget the preview gets blurrier instead, never the export
        preview_scale = qMin(preview_scale, PreviewBudgetScale(qMax(0, last - first + 1), W, H, preview_budget));
        image_size = QSize(qMax(1, qRound(W * preview_scale)), qMax(1, qRound(H * preview_scale)));
    }
    for(int i = first; i <= last; i++){
        Frame *f = all[i];
        // with the parent links restored: that is where an ancestor's global transform comes from
        frames.append(CloneForRender(f->total_sticks));
        frame_numbers.append(f->frame_number);
        // the clones keep total_sticks' order (it breaks z ties), so a layer is a set of indices
        QList<RenderLayer> layers;
        for(StickFigure *S : f->stick_figures){
            if(!S->layer_options.IsActive())
                continue;
            RenderLayer layer;
            layer.options = S->layer_options;
            for(StickData *s : S->stick_list){
                const int index = f->total_sticks.indexOf(s);
                if(index >= 0)
                    layer.sticks.append(index);
            }
            layers.append(layer);
        }
        frame_layers.append(layers);
    }
}

ImageExport::~ImageExport()
{
    for(const QList<StickData*> &clones : frames)
        qDeleteAll(clones);
}

/**
 * @details The render views wrap the snapshot's clones and die with the render scene when
 * this returns, while the clones live on until ~ImageExport() — so no view outlives its
 * data (~StickGraphicsItem reads data->view). The scene rect maps onto the whole image, so
 * a smaller image_size (the PREVIEW scale) renders the same canvas at a lower resolution.
 */
QImage ImageExport::RenderFrame(const QList<StickData*> &sticks, const QList<RenderLayer> &layers) const
{
    QGraphicsScene render_scene; //scena fittizia
    render_scene.setSceneRect(canvas_rect);
    QList<StickGraphicsItem*> views;
    for(StickData* s : sticks){
        views.append(new StickGraphicsItem(s));
        render_scene.addItem(views.last());
    }
    // same composition as the canvas (StickFigure::SyncLayerGroup()); the scene owns the groups
    // and deletes the views with them.
    // ponytail: QGraphicsEffect hands LayerEffect::draw() a QPixmap on this worker thread, safe
    // where the platform reports ThreadedPixmaps (Windows, offscreen). If that ever fails,
    // render each layer to a QImage and draw it through ApplyLayerEffects() directly.
    for(const RenderLayer &layer : layers){
        LayerGroupItem *group = new LayerGroupItem();
        group->effect->SetOptions(layer.options);
        render_scene.addItem(group);
        for(int index : layer.sticks)
            views[index]->setParentItem(group);
        group->UpdateZ(); // before render(): a paint-time z is too late for a one-pass render
    }
    // premoltiplicato: è il formato in cui il raster engine dipinge (su ARGB32 semplice ogni
    // span passava da una conversione). Il PNG salvato resta identico: è tutto opaco
    QImage render_img(image_size, QImage::Format_ARGB32_Premultiplied);
    render_img.fill(Qt::white);
    QPainter painter(&render_img); // painter che esegue il drawing sull immagine
    if(render_option != PREVIEW) // l'anteprima resta com'era, senza antialiasing come la tela
        painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
    render_scene.render(&painter);
    painter.end();
    return render_img; // la scena distrugge qui le sue view; i cloni li libera ~ImageExport()
}

/**
 * @details The QThread entry point. Renders every snapshotted frame: into preview_frames
 * for PREVIEW, otherwise to its own numbered file, with the frame number spliced into the
 * file name before the extension. The PNGs of the video modes are scratch files read back
 * once, so they are written at zlib level 1 (quality 80) rather than the default; the
 * user-facing image sequence (NONE) keeps the default. AVI writes no image files: each
 * frame goes straight into the .avi (MjpegAviWriter), and a failed video is deleted. Then
 * announces completion with ImageExportFinished() and schedules its own destruction
 * (deleteLater()).
 */
void ImageExport::run()
{
    MjpegAviWriter avi;
    if(render_option == AVI && !avi.Open(video_file, image_size, video_fps))
        video_error = avi.error;
    for(int i = 0; i < frames.count() && video_error.isEmpty(); i++){
        QImage frame = RenderFrame(frames[i], frame_layers[i]);
        if(render_option == PREVIEW){
            preview_frames.append(frame);
            continue;
        }
        if(render_option == AVI){
            if(!avi.AddFrame(frame, jpeg_quality))
                video_error = avi.error;
            continue;
        }
        QString item_path = export_path;
        item_path.insert(export_path.lastIndexOf("."),"_"+QString::number(frame_numbers[i]));
        frame.save(item_path, nullptr, render_option == NONE ? -1 : 80);
        rendered_files.append(item_path); // the MFVIDEO encoder reads them back in this order
        if(render_option != NONE)
            emit ExportProgress(i + 1, 2 * frames.count());
    }
    // encoding happens here and not in MyMainWindow::ImageRenderOver(): that is a slot on
    // the UI thread, and encoding a whole animation would freeze it
    if(render_option == MFVIDEO){
#ifdef Q_OS_WIN
        WriteMp4WithMediaFoundation(video_file, rendered_files, video_fps, &video_error, [this](int encoded){
            emit ExportProgress(frames.count() + encoded, 2 * frames.count());
        });
#else
        // the mp4 entries are hidden outside Windows (MyMainWindow's constructor)
        video_error = "mp4 export is only available on Windows";
#endif
    }
    if(render_option == AVI && video_error.isEmpty() && !avi.Close())
        video_error = avi.error;
    if(render_option == AVI && !video_error.isEmpty()){
        avi.Close(); // no-op when Open() failed; releases the file so it can be removed
        QFile::remove(video_file);
    }
    emit ImageExportFinished(render_option);
    quit();
    deleteLater();
}
