#include "theme.h"

#include <QApplication>
#include <QFile>
#include <QPalette>

/**
 * @details The only place with interface colours. The stylesheet (resources/theme.qss) and the widgets' own
 * ones name palette roles, which Qt looks up in the application palette, so a new widget follows every scheme
 * by itself. Qt keeps the colours it looked up until the application stylesheet is set again: hence the
 * palette first, then the stylesheet, even if it is the same text.
 */
void ApplyColorScheme(int scheme)
{
    static const struct { QPalette::ColorRole role; QRgb color[SCHEME_COUNT]; } colors[] = {
        // light stays below white: many icons are white or have only a white outline
        //                            dark      light     midtone
        { QPalette::Window,          { 0x191919, 0xD2D2D2, 0x5C5C5C } },
        { QPalette::Button,          { 0x353535, 0xBEBEBE, 0x6C6C6C } },
        { QPalette::Base,            { 0x5A5A5A, 0xF2F2F2, 0x474747 } },
        { QPalette::Midlight,        { 0x5A5A5A, 0x8E8E8E, 0x8E8E8E } },
        { QPalette::Light,           { 0xD3D3D3, 0x6E6E6E, 0xC8C8C8 } },
        { QPalette::WindowText,      { 0xDDDDDD, 0x1E1E1E, 0xF5F5F5 } },
        { QPalette::Text,            { 0xDDDDDD, 0x1E1E1E, 0xF5F5F5 } },
        { QPalette::ButtonText,      { 0xDDDDDD, 0x1E1E1E, 0xF5F5F5 } },
        { QPalette::HighlightedText, { 0xDDDDDD, 0x1E1E1E, 0xF5F5F5 } },
        { QPalette::Highlight,       { 0x3D7848, 0x84C593, 0x3D7848 } },
        { QPalette::Link,            { 0x7FB8FF, 0x0645AD, 0xA8D0FF } } };
    QPalette palette = QApplication::palette();
    for(const auto &entry : colors)
        palette.setColor(entry.role, QColor(entry.color[scheme]));
    QApplication::setPalette(palette);

    QFile sheet(":/resources/theme.qss");
    sheet.open(QIODevice::ReadOnly);
    qApp->setStyleSheet(QString::fromUtf8(sheet.readAll()));
}
