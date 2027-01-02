#ifndef SHORTCUTS_H
#define SHORTCUTS_H

#include <QJsonObject>
#include <QKeySequence>
#include <QList>
#include <QWidget>

class QComboBox;
class QKeyEvent;
class QKeySequenceEdit;
class QLabel;
class QPushButton;

/// @brief Every keyboard shortcut the user can change, in the order of the Settings list (see the table in shortcuts.cpp).
enum ShortcutId {
    SC_UNDO, SC_REDO, SC_CLOSE_ANIMATION, SC_USER_MANUAL, SC_BRUSH, SC_ERASER,
    SC_DESELECT_PIXELS, SC_DELETE, SC_CANCEL, SC_FINISH, SC_DRAG_SELECTION, SC_COUNT
};

/**
 * @brief What Ctrl, Shift and Alt do while held with the mouse, in the order of the Settings list. Not here,
 *        because Qt's list widgets handle them: Shift+click on frames, Ctrl/Shift+click in the layer lists.
 */
enum HeldKeyId {
    HK_EDIT_POINTS, HK_ADD, HK_REMOVE, HK_DELETE_POINT, HK_SNAP, HK_BREAK_CURVE,
    HK_KEEP_SHAPE, HK_RIGID_CHAIN, HK_BRUSH_SIZE, HK_BRUSH_OPACITY, HK_MORPH_CHAIN, HK_COUNT
};

/**
 * @brief Whether the action's modifiers are down, maybe with others: HK_EDIT_POINTS and HK_ADD combine.
 * @param modifiers the mouse event's.
 */
bool IsHeld(HeldKeyId id, Qt::KeyboardModifiers modifiers);

/**
 * @brief The keys that trigger an action now: the user's key, or the default ones.
 * @return never empty.
 */
QList<QKeySequence> ShortcutKeys(int id);

/**
 * @brief The action a key press stands for, for keys read in a keyPressEvent() and not by a QShortcut.
 * @return a ShortcutId, or -1. An exact match wins; otherwise extra modifiers held down are ignored.
 */
int ShortcutOf(const QKeyEvent *event);

/**
 * @brief Gives @p target the action's keys, now and after every change.
 * @param target a QShortcut or a QAction.
 */
void BindShortcut(ShortcutId id, QObject *target);

/**
 * @brief Keeps the keys named in tooltips and labels right: each "{undo}", "{addToSelection}"... (the names in
 *        the tables of shortcuts.cpp) becomes the action's key, now and after every change. Looks once at every
 *        widget there is, so call it when the interface is built.
 */
void BindShortcutTexts();

/// @brief The changed shortcuts as config.json stores them: {"undo": {"key": "Ctrl+U", "default": "Ctrl+Z"}}.
QJsonObject ShortcutsToJson();

/**
 * @brief Replaces the changed shortcuts with the saved ones that still fit this version of SAM.
 * @param saved what ShortcutsToJson() returned, maybe in an older or newer version.
 */
void ShortcutsFromJson(const QJsonObject &saved);

/// @brief The "Keyboard shortcuts" tab of the Settings dialog. Nothing changes until Apply().
class ShortcutsPage : public QWidget
{
public:
    /// @param ok the dialog's OK button, disabled while two actions have the same key.
    explicit ShortcutsPage(QPushButton *ok, QWidget *parent = nullptr);

    /// @brief Makes the keys in the editors the current ones (the caller saves config.json).
    void Apply();

private:
    void Validate();

    QKeySequenceEdit *edits[SC_COUNT];
    QComboBox *held_combos[HK_COUNT];
    QLabel *clash_label;
    QPushButton *ok_button;
};

#endif // SHORTCUTS_H
