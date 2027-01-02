#ifndef TOOLPALETTE_H
#define TOOLPALETTE_H

#include <QList>
#include <QToolButton>

constexpr int BUTTON_RIM = 6; ///< what an icon button's border adds to its icon's side, in pixels

/**
 * @brief The tool buttons of one drawing mode (freehand or vector), at the right of the Draw Tools group:
 *        two rows, filled column by column, whose buttons shrink when the height or the width is short.
 */
class ToolPalette : public QWidget
{
public:
    static constexpr int BUTTON = 42;     ///< side of a tool button, in pixels
    static constexpr int MIN_BUTTON = 25; ///< the smallest side, the one of the .ui's icon buttons
    static constexpr int ROWS = 2;
    static constexpr int SPACING = 1;

    explicit ToolPalette(const QString &name) { setObjectName(name); }

    /// @brief Adds @p button after the others (the palette becomes its parent).
    void AddTool(QToolButton *button)
    {
        button->setParent(this);
        tools << button;
    }

    /// @brief The size that fits every button at @p side pixels.
    QSize SizeFor(int side) const
    {
        const int columns = (tools.size() + ROWS - 1) / ROWS;
        return QSize(columns * (side + SPACING) - SPACING, ROWS * (side + SPACING) - SPACING);
    }

    QSize sizeHint() const override { return SizeFor(BUTTON); }
    QSize minimumSizeHint() const override { return SizeFor(MIN_BUTTON); }

protected:
    void resizeEvent(QResizeEvent *) override
    {
        int side = BUTTON;
        while(side > MIN_BUTTON && (SizeFor(side).width() > width() || SizeFor(side).height() > height()))
            side--;
        for(int i = 0; i < tools.size(); i++){
            tools[i]->setFixedSize(side, side);
            tools[i]->setIconSize(QSize(side - BUTTON_RIM, side - BUTTON_RIM));
            tools[i]->move((i / ROWS) * (side + SPACING), (i % ROWS) * (side + SPACING));
        }
    }

private:
    QList<QToolButton*> tools;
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
    b->setIconSize(QSize(side - BUTTON_RIM, side - BUTTON_RIM));
    b->setFixedSize(side, side);
    b->setText(text);
    b->setToolTip(tip);
    b->setStyleSheet(ToolButtonStyle());
    return b;
}

#endif // TOOLPALETTE_H
