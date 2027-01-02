# Fail fast on a wrong kit: the sources need Qt 6 (built with 6.6.1)
lessThan(QT_MAJOR_VERSION, 6): error("SAM requires Qt 6 (built with 6.6.1). Select a Qt 6 kit in Projects > Build & Run.")

QT       += core gui

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

# network: the startup update check (updatecheck.cpp) and the samctl server (controlserver.cpp)
QT += network
# core-private: QZipReader, to read Krita .bundle files (kritabundle.cpp)
QT += core-private

CONFIG += c++11

VERSION = 0.14.0
# The one source of truth for the version. qmake writes it into version.h (APP_VERSION) in the
# build directory; the window title, the About box and the update check include that header.
# A header and not a -D define, because make does not track compiler flags: after a bump, a
# define left every object that was not otherwise rebuilt on the old version.
# Nothing installs the manual beside a development exe, so a debug build opens it from the source
# tree (MyMainWindow::on_actionUserManual_triggered()). Release builds leave it empty: a shipped
# binary carries no build-machine path.
CONFIG(debug, debug|release): SOURCE_MANUAL = $$PWD/manual/index.html
version_h.input = $$PWD/src/version.h.in
version_h.output = $$OUT_PWD/version.h
QMAKE_SUBSTITUTES += version_h
QMAKE_TARGET_COMPANY = "Matteo Vittorio Ricciutelli"
QMAKE_TARGET_PRODUCT = "SAM - Stickman Animation Maker"
QMAKE_TARGET_DESCRIPTION = "SAM - Stickman Animation Maker"
QMAKE_TARGET_COPYRIGHT = "Copyright (C) 2026 Matteo Vittorio Ricciutelli"

# The following define makes your compiler emit warnings if you use
# any Qt feature that has been marked deprecated (the exact warnings
# depend on your compiler). Please consult the documentation of the
# deprecated API in order to know how to port your code away from it.
DEFINES += QT_DEPRECATED_WARNINGS

# You can also make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
# You can also select to disable deprecated APIs only up to a certain version of Qt.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

# sources in src/, Designer forms in ui/: the repo root stays short so the
# README shows near the top of the GitHub page
INCLUDEPATH += $$PWD/src

SOURCES += \
    src/StickFigure.cpp \
    src/abrbrush.cpp \
    src/advancedcirclewidget.cpp \
    src/advancedlinewidget.cpp \
    src/advancedtab.cpp \
    src/advancedtaperwidget.cpp \
    src/animation.cpp \
    src/animationoptions.cpp \
    src/brushpicker.cpp \
    src/contentseed.cpp \
    src/controlserver.cpp \
    src/ffmpegexport.cpp \
    src/frame.cpp \
    src/framedata.cpp \
    src/framepresenter.cpp \
    src/gradientdialog.cpp \
    src/avimjpeg.cpp \
    src/imageexport.cpp \
    src/kritabundle.cpp \
    src/layeroptions.cpp \
    src/layeroptionsdialog.cpp \
    src/main.cpp \
    src/mymainwindow.cpp \
    src/myview.cpp \
    src/patternlibrary.cpp \
    src/shortcuts.cpp \
    src/sleeper.cpp \
    src/stick.cpp \
    src/stickdata.cpp \
    src/stickfiguredata.cpp \
    src/stkformat.cpp \
    src/textureoptionsdialog.cpp \
    src/theme.cpp \
    src/updatecheck.cpp \
    src/morphrig.cpp \
    src/vectorshape.cpp \
    src/widget.cpp

HEADERS += \
    src/StickFigure.h \
    src/abrbrush.h \
    src/advancedcirclewidget.h \
    src/advancedlinewidget.h \
    src/advancedtab.h \
    src/advancedtaperwidget.h \
    src/animation.h \
    src/animationoptions.h \
    src/brushpicker.h \
    src/contentseed.h \
    src/controlserver.h \
    src/ffmpegexport.h \
    src/frame.h \
    src/framedata.h \
    src/framepresenter.h \
    src/gradientdialog.h \
    src/avimjpeg.h \
    src/imageexport.h \
    src/kritabundle.h \
    src/layeroptions.h \
    src/layeroptionsdialog.h \
    src/mfvideo.h \
    src/mymainwindow.h \
    src/myview.h \
    src/patternlibrary.h \
    src/shortcuts.h \
    src/sleeper.h \
    src/stick.h \
    src/stickdata.h \
    src/stickfiguredata.h \
    src/stkformat.h \
    src/style.h \
    src/textureoptionsdialog.h \
    src/theme.h \
    src/toolpalette.h \
    src/updatecheck.h \
    src/uiItems.h \
    src/variations.h \
    src/morphrig.h \
    src/vectorshape.h \
    src/widget.h

FORMS += \
    ui/advancedcirclewidget.ui \
    ui/advancedlinewidget.ui \
    ui/advancedtab.ui \
    ui/advancedtaperwidget.ui \
    ui/animationoptions.ui \
    ui/ffmpegexport.ui \
    ui/mymainwindow.ui \
    ui/widget.ui

# Linux install layout (make install INSTALL_ROOT=<dir>), used by installer/build-appimage.sh.
# The bundled content goes to share/sam/content, and SeedBundledContent() copies it into
# ~/Documents/SAM at startup: a package cannot write into a user's home at install time,
# which is what SAM.iss does on Windows.
unix:!macx:!android {
    isEmpty(PREFIX): PREFIX = /usr
    target.path = $$PREFIX/bin
    desktop.files = $$PWD/installer/linux/sam.desktop
    desktop.path = $$PREFIX/share/applications
    icon.files = $$PWD/installer/linux/sam.png
    icon.path = $$PREFIX/share/icons/hicolor/256x256/apps
    content.files = $$PWD/installer/content/*
    content.path = $$PREFIX/share/sam/content
    notices.files = $$PWD/LICENSE $$PWD/NOTICE.md $$PWD/LICENSES
    notices.path = $$PREFIX/share/doc/sam
    # Help > User manual opens share/sam/manual/index.html
    manual.files = $$PWD/manual
    manual.path = $$PREFIX/share/sam
    INSTALLS += target desktop icon content notices manual
}

RESOURCES += \
    myres.qrc
# Each build compiles in the license texts of the runtime libraries IT ships (MinGW on
# Windows, the AppImage's system libraries elsewhere), shown by MyMainWindow::ShowNotices().
win32: RESOURCES += resources/windows.qrc
!win32: RESOURCES += resources/linux.qrc

DISTFILES += \
    resources/Add_multiline_00003.png \
    resources/add_poly_00001.png \
    resources/add_poly_00002.png \
    resources/add_poly_00003.png
# Media Foundation: the H.264 encoder that ships with Windows, used by mfvideo.cpp for mp4
# without ffmpeg (mfuuid carries the MF_MT_*/MFVideoFormat_* GUIDs). Windows only: other
# builds have no mp4 export for now (imageexport.cpp, mymainwindow.cpp).
win32: SOURCES += src/mfvideo.cpp
win32: LIBS += -lmfplat -lmfreadwrite -lmfuuid -lole32
# zlib for the .nodemc gzip container (stkformat.cpp): Qt Core exports its bundled copy on
# Windows; elsewhere Qt may use the system one, so link it explicitly
unix: LIBS += -lz

RC_ICONS = resources/samIcon.ico
