#include "widget.h"
#include <QApplication>
#include "controlserver.h"
#include "mymainwindow.h"
Widget *my_widget;
/**
 * @details `SAM --headless [--server <name>]` runs without a window on screen (the offscreen
 * platform, no display needed) and is driven over the ControlServer by samctl; a normal start
 * also serves ControlServer::DefaultName() so samctl can attach to it. The arguments are read
 * before QApplication exists because the platform must be chosen before it is created.
 */
int main(int argc, char *argv[])
{
    bool headless = false;
    QString server_name = ControlServer::DefaultName();
    for(int i = 1; i < argc; i++){
        const QByteArray arg(argv[i]);
        if(arg == "--headless")
            headless = true;
        else if(arg == "--server" && i + 1 < argc)
            server_name = QString::fromLocal8Bit(argv[++i]);
    }
    if(headless){
        qputenv("QT_QPA_PLATFORM", "offscreen");
#ifdef Q_OS_WIN
        // offscreen on Windows reads fonts through FreeType from QT_QPA_FONTDIR only: without
        // it the font list is empty and text sticks render without their font
        if(qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
            qputenv("QT_QPA_FONTDIR", (qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows"))
                                       + QStringLiteral("/Fonts")).toLocal8Bit());
#endif
    }
    QApplication a(argc, argv);
    ApplyColorScheme(SCHEME_DARK); // before any widget is measured; Widget::ReadJson() applies the saved one
    MyMainWindow w(nullptr, headless);
    Widget* myW = new Widget();
    my_widget = myW;
    w.setCentralWidget(myW);
    if(headless){
        w.resize(1600, 1000); // shown, on the offscreen platform: synthetic input needs a window
        w.show();
    } else {
        w.showMaximized();
    }
    w.view = myW->view;
    w.central_w = myW;
    w.DoConnections();
    ControlServer control(&w, myW->view, headless);
    control.Listen(server_name);
    return a.exec();
}
