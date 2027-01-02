QT += core gui widgets testlib core-private
# network: QLocalServer, used by controlserver.cpp (samctl)
QT += network
CONFIG += c++17 console
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_characterization

INCLUDEPATH += ../src

# absolute path of this directory, so the tests find data/ regardless of the
# shadow-build working directory
DEFINES += TESTS_SOURCE_DIR=\\\"$$PWD\\\"

# App sources under test: the model/undo/serialization layer plus the advanced-tab widgets
# that animation.cpp's updateTab() needs. widget.cpp/mymainwindow.cpp are NOT linked (their
# constructors do file I/O and dialogs); the globals they own are defined in test_globals.cpp.
SOURCES += \
    tst_characterization.cpp \
    test_globals.cpp \
    ../src/abrbrush.cpp \
    ../src/StickFigure.cpp \
    ../src/advancedcirclewidget.cpp \
    ../src/advancedlinewidget.cpp \
    ../src/advancedtab.cpp \
    ../src/advancedtaperwidget.cpp \
    ../src/animation.cpp \
    ../src/brushpicker.cpp \
    ../src/contentseed.cpp \
    ../src/controlserver.cpp \
    ../src/frame.cpp \
    ../src/framedata.cpp \
    ../src/gradientdialog.cpp \
    ../src/avimjpeg.cpp \
    ../src/imageexport.cpp \
    ../src/kritabundle.cpp \
    ../src/layeroptions.cpp \
    ../src/patternlibrary.cpp \
    ../src/framepresenter.cpp \
    ../src/myview.cpp \
    ../src/shortcuts.cpp \
    ../src/stick.cpp \
    ../src/stickdata.cpp \
    ../src/stickfiguredata.cpp \
    ../src/stkformat.cpp \
    ../src/theme.cpp \
    ../src/morphrig.cpp \
    ../src/vectorshape.cpp

HEADERS += \
    ../src/abrbrush.h \
    ../src/StickFigure.h \
    ../src/advancedcirclewidget.h \
    ../src/advancedlinewidget.h \
    ../src/advancedtab.h \
    ../src/advancedtaperwidget.h \
    ../src/animation.h \
    ../src/brushpicker.h \
    ../src/contentseed.h \
    ../src/controlserver.h \
    ../src/frame.h \
    ../src/framedata.h \
    ../src/framepresenter.h \
    ../src/gradientdialog.h \
    ../src/myview.h \
    ../src/shortcuts.h \
    ../src/stick.h \
    ../src/stickdata.h \
    ../src/stickfiguredata.h \
    ../src/toolpalette.h \
    ../src/theme.h \
    ../src/mfvideo.h \
    ../src/avimjpeg.h \
    ../src/imageexport.h \
    ../src/kritabundle.h \
    ../src/layeroptions.h \
    ../src/patternlibrary.h \
    ../src/stkformat.h \
    ../src/style.h \
    ../src/uiItems.h \
    ../src/variations.h \
    ../src/morphrig.h \
    ../src/vectorshape.h

# Media Foundation: the Windows H.264 encoder used by mfvideo.cpp (Windows builds only)
win32: SOURCES += ../src/mfvideo.cpp
win32: LIBS += -lmfplat -lmfreadwrite -lmfuuid -lole32
# zlib for the .nodemc reader (stkformat.cpp), see SAM.pro
unix: LIBS += -lz

# the app stylesheet alone, not all of myres.qrc
theme.files = ../resources/theme.qss
theme.base = ..
theme.prefix = /
RESOURCES += theme

FORMS += \
    ../ui/advancedcirclewidget.ui \
    ../ui/advancedlinewidget.ui \
    ../ui/advancedtab.ui \
    ../ui/advancedtaperwidget.ui
