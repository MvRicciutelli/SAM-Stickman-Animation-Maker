#ifndef TOOLPALETTE_H
#define TOOLPALETTE_H

#include <QGridLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>

/**
 * @brief The tool buttons of one drawing mode (freehand or vector), beside the canvas: rows of two,
 *        or of as many as fit once the user resizes it, with a scroll bar when the height is short.
 */
class ToolPalette : public QScrollArea
{
public:
    static constexpr int BUTTON = 42; ///< side of a tool button, in pixels

    explicit ToolPalette(const QString &name)
    {
        setObjectName(name);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // the rows adapt to the width instead
        setWidgetResizable(true);
        QWidget *page = new QWidget;
        grid = new QGridLayout(page);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(1);
        grid->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        setWidget(page);
        setMinimumWidth(WidthFor(1));
    }

    /// @brief Adds @p button after the others (the palette becomes its parent).
    void AddTool(QWidget *button)
    {
        const int cell = grid->count();
        grid->addWidget(button, cell / columns, cell % columns);
    }

    /// @brief The width that fits @p count buttons a row, with room for the scroll bar.
    int WidthFor(int count) const
    {
        return count * (BUTTON + grid->spacing()) - grid->spacing() + verticalScrollBar()->sizeHint().width();
    }

    QSize sizeHint() const override { return QSize(WidthFor(2), QScrollArea::sizeHint().height()); }

protected:
    /// The scroll bar's room is always left out, shown or not, so its appearing never changes the rows.
    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        int fit = 1;
        while(WidthFor(fit + 1) <= width())
            fit++;
        if(fit == columns)
            return;
        columns = fit;
        QList<QLayoutItem*> items;
        while(QLayoutItem *item = grid->takeAt(0))
            items << item;
        for(int i = 0; i < items.size(); i++)
            grid->addItem(items[i], i / columns, i % columns);
    }

private:
    QGridLayout *grid;
    int columns = 2;
};

/// @details The panels' tool buttons (draw mode, vector): flat until hovered (raised), sunken while
/// pressed or active, like Paint's tool buttons.
inline QString ToolButtonStyle()
{
    return
        "QToolButton { border: 2px solid transparent; background: transparent; padding: 0px; }"
        "QToolButton:hover { border: 2px outset #c0c0c0; background: #e8e8e8; }"
        "QToolButton:checked { border: 2px inset #c0c0c0; background: #ffffff; }"
        "QToolButton:checked:hover { background: #e4ecf8; }"
        "QToolButton:pressed { border: 2px inset #a0a0a0; background: #c8c8c8; }";
}

constexpr int SMALL_BUTTON = 30; ///< side of a panel's icon button (layers, brush library), in pixels

/**
 * @brief A flat icon button, @p side pixels square with its border: a palette's tools and the button rows of the panels.
 * @param text the button's name for screen readers and samctl; never drawn.
 */
inline QToolButton *NewIconButton(QWidget *parent, const QIcon &icon, const QString &text, const QString &tip,
                                  int side = SMALL_BUTTON)
{
    QToolButton *b = new QToolButton(parent);
    b->setIcon(icon);
    b->setIconSize(QSize(side - 6, side - 6));
    b->setFixedSize(side, side);
    b->setText(text);
    b->setToolTip(tip);
    b->setStyleSheet(ToolButtonStyle());
    return b;
}

#endif // TOOLPALETTE_H
