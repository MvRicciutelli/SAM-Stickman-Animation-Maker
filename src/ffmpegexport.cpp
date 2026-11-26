#include "ffmpegexport.h"
#include "ui_ffmpegexport.h"

#include "widget.h"

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>
extern qint32 W;
extern qint32 H;
extern int FPS;
QString output_file = ""; ///< chosen output video path; kept in sync with the selected format
extern QString FFMPEGPath;
extern QDir program_folder;
extern QDir render_folder;
extern QDir my_video_export_folder;
extern Widget *my_widget;
/**
 * @details Pre-fills the fps control from the current animation FPS and marks the dialog
 * WA_DeleteOnClose so closing it via the window X actually destroys it (otherwise it is
 * only hidden and the pointer in MyMainWindow leaks). Outside Windows the mp4 radio is
 * hidden, since mp4 is encoded by Media Foundation (mfvideo.h), and avi becomes the default.
 */
FfmpegExport::FfmpegExport(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::FfmpegExport)
{
    ui->setupUi(this);
    ui->fpsSpinbox->setValue(FPS);
#ifndef Q_OS_WIN
    ui->mp4RadioBtn->setVisible(false);
    ui->aviRadioButton->setChecked(true);
#endif
    // ffmpeg is not shipped with the program (NOTICE.md): here the user points at their own
    // installation, which is what enables the formats other than mp4
    locate_ffmpeg_btn = new QPushButton(tr("Locate FFmpeg..."), this);
    ui->verticalLayout->addWidget(locate_ffmpeg_btn);
    connect(locate_ffmpeg_btn, &QPushButton::clicked, this, [this](){
        LocateFfmpeg(this);
        RefreshFfmpegAvailability(); // re-enable the formats straight away, not at the next opening
    });
    RefreshFfmpegAvailability();
    // without this, closing the window from the X only hides it: it is never destroyed
    setAttribute(Qt::WA_DeleteOnClose);
}

FfmpegExport::~FfmpegExport()
{
    delete ui;
}


//https://walterebert.com/blog/creating-wmv-videos-with-ffmpeg/
// https://hamelot.io/visualization/using-ffmpeg-to-convert-a-set-of-images-into-a-video/
// https://trac.ffmpeg.org/wiki/Encode/MPEG-4
/**
 * @details Assembles the ffmpeg command line and emits it. First it (re)creates the
 * scratch render folder MyMainWindow::StartFFMPEGRender() will fill with img_%d.png
 * frames, then builds the common arguments (framerate, image2 muxer, size, input
 * pattern) and appends codec flags for the checked format radio (wmv/mp4/avi; gif needs
 * none). The result travels through ExportVideo() to MyMainWindow::StartFFMPEGRender().
 */
void FfmpegExport::on_exportVideoBtn_clicked()
{
    // first every frame is saved as an image, then ffmpeg turns them into a video
    QString image_path = program_folder.path()+"/render";
    render_folder = QDir(image_path);
    QString img_name = image_path+"/img";
    if(render_folder.exists()){
        qDebug("folder located");
    }
    else{
        qDebug("folder created");
        render_folder.mkpath(image_path);
    }
    render_folder.setPath(image_path);

#ifdef Q_OS_WIN
    // mp4 does not go through ffmpeg: the Windows H.264 encoder encodes it (mfvideo.h), so
    // it works on an installation without ffmpeg. Elsewhere the mp4 radio is hidden.
    if(ui->mp4RadioBtn->isChecked()){
        emit ExportVideoMF(output_file, ui->fpsSpinbox->value());
        return;
    }
#endif

    QStringList param_list;
    param_list<<
                "-r"<<QString::number(ui->fpsSpinbox->value())<< // framerate
                "-f"<<"image2"<< // force format, image2 is the image muxer
                "-s"<<QString::number(W)+"x"+QString::number(H)<< //size
                "-i"<<img_name+"_%d.png"; //input location
    // -qscale:v and not -crf: crf is a private option of libx264/libvpx, which an LGPL build
    // does not contain, and the native encoders below ignored it with a warning
    if(ui->vmwRadioBtn->isChecked())
        param_list<<"-c:v"<<"msmpeg4"<<"-qscale:v"<<"2"; //codec
    else if(ui->aviRadioButton->isChecked())
       param_list<< "-c:v"<<"mpeg4"<<"-vtag"<<"xvid"<<"-qscale:v"<<"3"; //codec
    // gif has no codec to specify
    // -y: the output file was chosen with getSaveFileName, so it already exists - without
    // this ffmpeg waits on stdin for a confirmation nobody will ever give
    param_list<<"-y"<<output_file;
    // the ffmpeg may have been removed or moved since the dialog opened: ask again rather
    // than render every frame and then fail to launch it
    const bool have_ffmpeg = PromptForFfmpeg(this);
    RefreshFfmpegAvailability();
    if(!have_ffmpeg)
        return;
    emit ExportVideo(param_list);
}

/**
 * @details Asks for an output path with a file filter matching the checked format, then
 * (if confirmed) shows it, enables Export and stores it in output_file.
 */
void FfmpegExport::on_selectFolderBtn_clicked()
{
    QString file_name = "";
    if(ui->mp4RadioBtn->isChecked()){
       file_name = QFileDialog::getSaveFileName(this,tr("Export animation as an mp4 h264 video"),
                           my_video_export_folder.path(), "Mp4 video (*.mp4)");
    }
    else if(ui->vmwRadioBtn->isChecked()){
       file_name = QFileDialog::getSaveFileName(this,tr("Export animation as windows media video"),
                           my_video_export_folder.path(), "Windows media video (*.wmv)");
    }
    else if(ui->aviRadioButton->isChecked()){
       file_name = QFileDialog::getSaveFileName(this,tr("Export animation as a avi mpeg4-4 video"),
                           my_video_export_folder.path(), "avi video (*.avi)");
    }
    else if(ui->gifRadioBtn->isChecked()){
       file_name = QFileDialog::getSaveFileName(this,tr("Export animation as a gif"),
                           my_video_export_folder.path(), "gif  (*.gif)");
    }
    if(file_name.length()>0){
        ui->folderLabel->setText(file_name);
        ui->exportVideoBtn->setEnabled(true);
        output_file = file_name;
    }

}

/**
 * @details Truncates output_file back to (and including) the last '.', then appends the
 * new extension, so "clip.mp4" -> "clip.avi". Does nothing if no file has been chosen
 * yet, or if the name has no extension to replace.
 */
void FfmpegExport::ReplaceOutputExtension(const QString &extension)
{
    if(output_file.length()<=1)
        return;
    int dot = output_file.lastIndexOf(".");
    if(dot == -1) // no extension to replace
        return;
    output_file.truncate(dot+1); // keep everything up to and including the dot
    output_file.append(extension);
}

void FfmpegExport::on_aviRadioButton_clicked()
{
    ReplaceOutputExtension("avi");
}

void FfmpegExport::on_mp4RadioBtn_clicked()
{
    ReplaceOutputExtension("mp4");
}

void FfmpegExport::on_vmwRadioBtn_clicked()
{
    ReplaceOutputExtension("wmv");
}

void FfmpegExport::on_gifRadioBtn_clicked()
{
    ReplaceOutputExtension("gif");
}

/**
 * @details One reader for the remembered path, so the dialog's format enablement, the
 * export button and MyMainWindow::ImageRenderOver()'s process launch cannot disagree about
 * whether an ffmpeg is available. Outside Windows an ffmpeg on PATH counts too: that is
 * where a distribution package puts it, so most users never need "Locate FFmpeg...".
 */
QString ResolveFfmpeg()
{
    if(QFile::exists(FFMPEGPath))
        return FFMPEGPath;
#ifdef Q_OS_WIN
    return QString();
#else
    return QStandardPaths::findExecutable("ffmpeg");
#endif
}

/**
 * @details On Windows mp4 needs nothing installed (Windows encodes it, mfvideo.h), while
 * wmv, avi and gif are rendered by an ffmpeg the user owns; elsewhere every format is.
 * The path goes through Widget::WriteJson() so it outlives the session. The executable is
 * called ffmpeg.exe on Windows and ffmpeg elsewhere.
 */
bool LocateFfmpeg(QWidget *parent)
{
#ifdef Q_OS_WIN
    const QString executable = "ffmpeg.exe";
#else
    const QString executable = "ffmpeg";
#endif
    const QString file_name = QFileDialog::getOpenFileName(parent,QObject::tr("find FFMPEG executable file"),
                       my_video_export_folder.path(), "ffmpeg ("+executable+")");
    if(!QFile::exists(file_name)) // cancelled
        return false;
    if(QFileInfo(file_name).fileName().compare(executable,Qt::CaseInsensitive)!=0){
        QMessageBox::warning(parent,"FFMPEG location","That file is not an "+executable+".");
        return false;
    }
    FFMPEGPath = file_name;
    my_widget->WriteJson(); // otherwise the path is lost when the program closes
    return true;
}

/**
 * @details Shared by the first-run check (Widget constructor, outside Windows), the opening
 * of the export dialog outside Windows and the Export button, so the three say the same
 * thing. The install hint names the platform's usual source; "Locate FFmpeg..." covers a
 * build that is not on PATH (a static download, a custom prefix).
 */
bool PromptForFfmpeg(QWidget *parent)
{
    if(!ResolveFfmpeg().isEmpty())
        return true;
#ifdef Q_OS_WIN
    const QString text = QObject::tr("wmv, avi and gif export need FFmpeg, which is not included "
        "with SAM.\n\nDownload it from https://ffmpeg.org, or locate an ffmpeg.exe you already have.");
#else
    const QString text = QObject::tr("Video export needs FFmpeg, which is not included with SAM.\n\n"
        "Install it with your distribution's package manager (for example: sudo apt install ffmpeg), "
        "or locate an ffmpeg executable you already have.");
#endif
    QMessageBox box(QMessageBox::Warning, QObject::tr("FFmpeg not found"), text, QMessageBox::Close, parent);
    QPushButton *locate = box.addButton(QObject::tr("Locate FFmpeg..."), QMessageBox::ActionRole);
    box.exec();
    if(box.clickedButton() == locate)
        LocateFfmpeg(parent);
    return !ResolveFfmpeg().isEmpty();
}

/**
 * @details Disabling the ffmpeg radios beats letting the user pick a format whose export
 * would then quietly never start. On Windows mp4 is never disabled - it does not go through
 * ffmpeg - and is force-selected when it is the only thing left available. Elsewhere every
 * format is ffmpeg's, so without one there is nothing to export and the file picker is
 * disabled too.
 */
void FfmpegExport::RefreshFfmpegAvailability()
{
    const QString ffmpeg = ResolveFfmpeg();
    const bool have_ffmpeg = !ffmpeg.isEmpty();
    ui->aviRadioButton->setEnabled(have_ffmpeg);
    ui->vmwRadioBtn->setEnabled(have_ffmpeg);
    ui->gifRadioBtn->setEnabled(have_ffmpeg);
#ifdef Q_OS_WIN
    if(!have_ffmpeg)
        ui->mp4RadioBtn->setChecked(true);
    locate_ffmpeg_btn->setToolTip(have_ffmpeg ? ffmpeg
        : tr("wmv, avi and gif are rendered by ffmpeg, which is not included; mp4 does not need it"));
#else
    ui->selectFolderBtn->setEnabled(have_ffmpeg);
    if(!have_ffmpeg)
        ui->exportVideoBtn->setEnabled(false);
    locate_ffmpeg_btn->setToolTip(have_ffmpeg ? ffmpeg
        : tr("Video export needs ffmpeg, which is not included: install it with your package manager"));
#endif
}

/**
 * @details Non-recursive wipe: lists the plain files in `path` and removes them one by
 * one, leaving any subdirectories in place. Called to clear the scratch render folder
 * before writing a fresh image sequence.
 */
void EmptyDirectory(QString path){
    QDir dir(path);
    dir.setNameFilters(QStringList() << "*.*");
    dir.setFilter(QDir::Files);
    foreach(QString dir_file, dir.entryList())
    {
        dir.remove(dir_file);
    }
}
