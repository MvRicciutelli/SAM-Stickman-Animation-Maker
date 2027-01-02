#ifndef MYMAINWINDOW_H
#define MYMAINWINDOW_H

#include <QMainWindow>
#include "myview.h"
#include "widget.h"
#include <QObject>
#include <QPointer>
class QProgressDialog;
namespace Ui {
class MyMainWindow;
}

/**
 * @brief The application's top-level window: holds the canvas and toolbar and owns the
 *        File/Export menu.
 *
 * MyMainWindow is the shell around the editor. Its `view` is the MyView canvas (the
 * document lives there, see myview.h) and `central_w` is the Widget with the toolbar
 * and side panels (widget.h). This class itself only adds the menu-bar actions —
 * save/load a single figure (*.stck) or a whole animation (*.sam), the New/Options
 * commands, and the three video/image export paths — plus the autosave and
 * close-with-unsaved-changes handling. The heavy lifting is delegated: model edits to
 * `view`/`view->my_animation`, rendering and the AVI/mp4 encoding to the ImageExport
 * thread, other formats to the user's ffmpeg.
 */
class MyMainWindow : public QMainWindow
{
    Q_OBJECT

public:
    /**
     * @brief Sets up the UI.
     * @param parent parent widget (Qt ownership).
     * @param headless true for `SAM --headless` (samctl): skips the startup update check,
     *        whose prompt nobody would answer.
     */
    explicit MyMainWindow(QWidget *parent = nullptr, bool headless = false);
    ~MyMainWindow();
    MyView *view;      ///< the animation canvas / document owner (myview.h)
    Widget *central_w; ///< the toolbar + side panels (widget.h)

    /**
     * @brief Wires the signals this window listens to (view->AutoSaveTrigger → AutoSave, the
     *        animation tab bar, the undo relay that keeps the tab titles' "*" current).
     *        Called once during startup, after `view` exists.
     */
    void DoConnections();

    /**
     * @brief Renders every frame to a numbered image via a background ImageExport thread.
     * @param path output path template for the image sequence.
     * @param option NONE / AVI / FFMPEG / MFVIDEO — what ImageRenderOver() does when done.
     * @param video_file MFVIDEO and AVI: destination video file.
     * @param video_fps MFVIDEO and AVI: frame rate of the encoded video.
     * @param jpeg_quality AVI only: JPEG quality of each frame, 1 to 100.
     * @param scale AVI only: output size relative to the canvas.
     * @param first_frame index in frame_list of the first frame to render.
     * @param last_frame index in frame_list of the last frame to render; -1 = the last one.
     *
     * Refuses to start a second export while one is running. On completion
     * ImageRenderOver() stops (NONE), runs ffmpeg (FFMPEG) or reports a video error.
     */
    void ExportImageSequence(QString path, int option, QString video_file = "", int video_fps = 24,
                             int jpeg_quality = 90, qreal scale = 1, int first_frame = 0,
                             int last_frame = -1);

    /**
     * @brief Opens the ffmpeg export options dialog (single instance) and, on accept,
     *        runs the image sequence + ffmpeg pipeline via StartFFMPEGRender().
     */
    void ExportUsingFFMPEG();
public slots:
    /**
     * @brief Applies the values from the Animation Options dialog (fps, W/H, handle size,
     *        autosave interval) and resizes the scene via MyView::SizeChange().
     * @param option_val reposition mode forwarded to SizeChange (REPO/REPOSCALE/NOREPO).
     */
    void GetAnimationParams(int option_val);

    /**
     * @brief Kicks off the ffmpeg render: stores the chosen options, then exports the
     *        image sequence that ImageRenderOver() will hand to ffmpeg.
     * @param options ffmpeg command-line arguments from the export dialog.
     */
    void StartFFMPEGRender(QStringList options);

    /**
     * @brief Kicks off the mp4 render: exports the image sequence that the ImageExport
     *        thread then encodes with the Windows H.264 encoder (no ffmpeg involved).
     * @param file destination .mp4 path chosen in the export dialog.
     * @param fps frame rate chosen in the export dialog.
     */
    void StartMediaFoundationRender(QString file, int fps);

    /**
     * @brief Autosave slot (bound to view->AutoSaveTrigger): saves to the current path.
     */
    void AutoSave();

    /**
     * @brief Called when the ImageExport thread finishes: frees it, then runs ffmpeg,
     *        reports an AVI/mp4 error or stops, per the option passed to ExportImageSequence().
     * @param option NONE / AVI / FFMPEG / MFVIDEO.
     */
    void ImageRenderOver(int option);
private slots:
    void on_actionsave_triggered();

    void on_actionload_triggered();

    void on_actionsave_animation_triggered();

    void on_actionload_animation_triggered();

    void on_actionexport_as_AVI_file_triggered();

    void on_actionsave_animation_current_triggered();

    void on_actionNew_Blank_Animation_triggered();

    void on_actionAnimation_Options_triggered();

    /** @brief File > Close animation: closes the active tab (CloseAnimation()). */
    void on_actionCloseAnimation_triggered();

    /**
     * @brief File > Settings: edits the app-wide preferences (handle size, colour scheme), saved in config.json.
     */
    void on_actionSettings_triggered();

    void on_actionExport_video_using_FFMPEG_triggered();

    void on_actionExport_as_image_sequence_triggered();

    void on_actionExport_as_mp4_triggered();

    /**
     * @brief Opens the user manual (manual/index.html, installed beside the program) in the
     *        system's web browser; warns when it is not installed.
     */
    void on_actionUserManual_triggered();

    void on_actionAbout_triggered();

    /**
     * @brief Shows Qt's own about box (version, LGPLv3 notice) via QMessageBox::aboutQt().
     *        Required credit for the LGPLv3-licensed Qt libraries this app links against.
     */
    void on_actionAboutQt_triggered();

    /**
     * @brief Shows NOTICE.md (compiled in as a resource) — the bundled brushes and patterns with
     *        their authors and licenses, and the third-party software SAM is built with — plus,
     *        one tab each, the full license texts it cites (the LICENSES folder).
     */
    void on_actionThirdPartyNotices_triggered();

    /**
     * @brief Shows SAM's own license, read-only: it is accepted in the installer.
     */
    void on_actionTerms_and_Conditions_triggered();

    /** @brief Selection > Deselect: clears the figure/stick selection. */
    void on_actionDeselect_triggered();
    /** @brief Selection > Select inverse: inverts the figure/stick selection. */
    void on_actionSelectInverse_triggered();
    /** @brief Selection > Deselect pixels (draw mode only). */
    void on_actionDeselectPixels_triggered();
    /** @brief Selection > Select inverse pixels (draw mode only). */
    void on_actionSelectInversePixels_triggered();
    /** @brief Selection > Smooth selection...: asks a width and smooths the pixel selection. */
    void on_actionSmoothSelection_triggered();
    /** @brief Selection > Grow selection...: asks a distance and grows the pixel selection. */
    void on_actionGrowSelection_triggered();
    /** @brief Selection > Shrink selection...: asks a distance and shrinks the pixel selection. */
    void on_actionShrinkSelection_triggered();
    /**
     * @brief Selection > Lasso selection: switches the figure rubber band's shape.
     * @param on true for lasso, false for rectangle
     */
    void on_actionLassoSelection_toggled(bool on);
    /** @brief Shows/enables the pixel entries for the current draw state. */
    void on_menuSelection_aboutToShow();

private:
    Ui::MyMainWindow *ui;

    /**
     * @brief The notices dialog behind both Help entries.
     * @param tab index of the tab to open on (0 = NOTICE.md, 1 = SAM's LICENSE).
     */
    void ShowNotices(int tab);

    /**
     * @brief Imports the stickfigures of a Stick Nodes movie clip (.nodemc): asks where its
     *        frames go and which layers to take, then adds them as one undo step.
     * @param file_name the .nodemc file.
     */
    void ImportMovieClip(const QString &file_name);

    // ---- open animations (tabs). The documents live in view->documents; the tab bar
    // ---- (central_w->animation_tabs) only mirrors them, through SyncAnimationTabs(). ----
    int untitled_count = 0; ///< numbers the "Untitled N" tabs
    QPointer<QProgressDialog> export_progress; ///< bar of the ffmpeg/mp4 export being rendered; null once the user closes it

    /// @brief Rebuilds the tab bar from view->documents: one tab each, titled, the active one current.
    void SyncAnimationTabs();
    /// @brief The tab title of @p doc: its file name, or "Untitled N", with "*" when it has unsaved work.
    QString DocumentTitle(const AnimationDocument *doc) const;
    /// @brief True while a playback is running: it renders and returns to the active document.
    bool PlaybackRunning() const;
    /**
     * @brief Puts @p doc on screen (MyView::ActivateDocument()) and mirrors it on the tab bar.
     *        Closes the Animation Options dialog first: it was filled with the old canvas size.
     */
    void ShowDocument(AnimationDocument *doc);
    /**
     * @brief The tab bar's user switch: shows that document, or puts the tab back during playback.
     * @param index tab index == index in view->documents.
     */
    void AnimationTabChanged(int index);
    /**
     * @brief Closes one animation: asks to save it when it has unsaved work, then frees it. The
     *        last animation closes the program instead, as closing the window does.
     * @param doc a document of view->documents.
     * @return false when nothing was closed (playback, or the user cancelled the prompt).
     */
    bool CloseAnimation(AnimationDocument *doc);
    /**
     * @brief Saves the active animation.
     * @param save_as true: asks for the file (Save As); false: writes the document's file, asking
     *        only when it has none.
     * @return true when the file was written; false when the user cancelled or the write failed
     *         (already reported).
     */
    bool SaveActiveAnimation(bool save_as);
    /**
     * @brief The unsaved-work prompt for the active animation: Save / Discard / Cancel.
     * @return true when the caller may go on (saved, discarded, or nothing to save); false on
     *         Cancel or a save that did not happen.
     */
    bool MaybeSaveActive();

    // QWidget interface
protected:
    virtual void closeEvent(QCloseEvent *event) override;
};

#endif // MYMAINWINDOW_H
