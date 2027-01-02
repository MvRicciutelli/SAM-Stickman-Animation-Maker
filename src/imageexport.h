#ifndef IMAGEEXPORT_H
#define IMAGEEXPORT_H

#include "myview.h"

#include <QObject>
#include <QThread>

// --- What ImageExport should do, both as the render mode and as the value carried by
// --- ImageExportFinished so MyMainWindow::ImageRenderOver() knows the next step.
#define FFMPEG 1   ///< render an image sequence, then feed it to ffmpeg
#define AVI 2      ///< render frames straight into a Motion-JPEG .avi (avimjpeg.h), no files in between
#define PREVIEW 3  ///< don't write files: pre-render frames into MyView::preview_list for playback
#define NONE 0     ///< render an image sequence and stop (plain export)
#define MFVIDEO 4  ///< render an image sequence, then encode it to .mp4 with Windows' own encoder

extern MyView *V; ///< the single canvas instance; the source of the frames to render

/**
 * @brief Background worker that renders the animation's frames to images off the UI
 *        thread, so exporting doesn't freeze the app.
 *
 * Created and started by MyMainWindow::ExportImageSequence(); on completion it emits
 * ImageExportFinished(option), which MyMainWindow::ImageRenderOver() turns into the
 * matching next step (run ffmpeg, report a video error, or nothing). AVI and MFVIDEO encode
 * on this thread; AVI writes no image files at all. PREVIEW is the odd one out:
 * it renders into memory (preview_frames, which MySleeper turns into pixmaps) instead
 * of to disk. The thread self-destructs (deleteLater()) once run() returns.
 *
 * run() NEVER reads the live animation: the user keeps editing while it works, so the
 * constructor (UI thread) clones every frame's sticks and the canvas geometry first, and
 * run() renders only that snapshot.
 */
class ImageExport : public QThread
{
    Q_OBJECT
public:
    /**
     * @brief Snapshots the animation to render and stores the output path and mode.
     * @param parent parent QObject (passed to QThread so Qt can clean the thread up).
     * @param path output path template; the frame number is spliced in before the
     *        extension for each frame.
     * @param option one of NONE / FFMPEG / AVI / PREVIEW / MFVIDEO.
     * @param video_file MFVIDEO and AVI: destination video file.
     * @param video_fps MFVIDEO and AVI: frame rate of the encoded video.
     * @param jpeg_quality AVI only: JPEG quality of each frame, 1 to 100.
     * @param scale AVI only: output size relative to the canvas (W x H).
     * @param first_frame index in frame_list of the first frame to render.
     * @param last_frame index in frame_list of the last frame to render; -1 = the last one.
     */
    explicit ImageExport(QObject *parent = nullptr, QString path = "", int option = NONE,
                         QString video_file = "", int video_fps = 24, int jpeg_quality = 90,
                         qreal scale = 1, int first_frame = 0, int last_frame = -1);

    /**
     * @brief Frees the snapshot taken by the constructor.
     */
    ~ImageExport();

    QString video_file;         ///< MFVIDEO and AVI: destination video file
    int video_fps;              ///< MFVIDEO and AVI: frame rate of the encoded video
    int jpeg_quality = 90;      ///< AVI only: JPEG quality of each frame, 1 to 100
    QString video_error;        ///< MFVIDEO and AVI: empty on success, else why encoding failed
    QStringList rendered_files; ///< the frame images run() wrote, in playback order
    QList<QImage> preview_frames; ///< PREVIEW only: one image per frame, rendered at preview_scale
    qreal preview_scale = 1;    ///< PREVIEW only: preview_frames' size relative to the canvas
    /// PREVIEW only: the most bytes all preview_frames may take together (1 GiB); a test lowers it
    static qint64 preview_budget;

    /**
     * @brief The largest scale at which @p frames previews of @p w x @p h ARGB pixels fit @p budget.
     * @param frames number of frames to render.
     * @param w canvas width in pixels.
     * @param h canvas height in pixels.
     * @param budget bytes the previews may take together.
     * @return 1 when they fit at full size, else the scale (0..1) that makes them fit.
     */
    static qreal PreviewBudgetScale(int frames, int w, int h, qint64 budget);
signals:
    /**
     * @brief Emitted from run() when rendering ends; carries the mode so the receiver
     *        (MyMainWindow::ImageRenderOver()) knows what to do next.
     * @param option the render mode that just finished.
     */
    void ImageExportFinished(int option);

    /**
     * @brief FFMPEG and MFVIDEO: emitted from run() after each rendered or encoded frame.
     * @param done steps completed so far.
     * @param total steps of the whole export: one to render and one to encode each frame.
     *        In FFMPEG mode the encode half is ffmpeg's (MyMainWindow::ImageRenderOver()).
     */
    void ExportProgress(int done, int total);
public slots:


    // QThread interface
protected:
    virtual void run() override;

private:
    // erano globali a livello di file: un'anteprima avviata durante un export li
    // sovrascriveva, e l'export finiva senza mai encodare il video
    QString export_path;                  ///< output path template
    int render_option = NONE;             ///< render mode
    QList<QList<StickData*>> frames;      ///< per frame, Clone()s of its total_sticks (z order)
    QList<int> frame_numbers;             ///< frame_number of each entry of `frames`

    /// @brief One figure of a snapshotted frame that renders through its LayerOptions.
    struct RenderLayer {
        QList<int> sticks;      ///< indices of its sticks in the frame's entry of `frames`
        LayerOptions options;   ///< the figure's options at snapshot time
    };
    QList<QList<RenderLayer>> frame_layers; ///< per frame, its figures with active options
    QRectF canvas_rect;                   ///< my_rect at construction: the area rendered
    QSize image_size;                     ///< pixel size of each rendered image

    /**
     * @brief Flattens one snapshotted frame onto a white image of image_size.
     * @param sticks the frame's cloned sticks, in z order.
     * @param layers the figures among them that render as one LayerGroupItem.
     * @return the rendered frame.
     */
    QImage RenderFrame(const QList<StickData*> &sticks, const QList<RenderLayer> &layers) const;
};

#endif // IMAGEEXPORT_H
