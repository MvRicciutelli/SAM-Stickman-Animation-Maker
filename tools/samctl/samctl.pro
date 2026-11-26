# samctl: drives SAM from a terminal through SAM's ControlServer (docs/ARCH_CLI.md).
# A console program on purpose: SAM.exe is a GUI-subsystem app on Windows, with no usable stdout.
lessThan(QT_MAJOR_VERSION, 6): error("samctl requires Qt 6, like SAM")

QT = core network
CONFIG += console c++17
CONFIG -= app_bundle
TARGET = samctl

SOURCES += main.cpp

# installed next to SAM (make install INSTALL_ROOT=<AppDir>, installer/build-appimage.sh)
unix:!macx:!android {
    isEmpty(PREFIX): PREFIX = /usr
    target.path = $$PREFIX/bin
    INSTALLS += target
}
