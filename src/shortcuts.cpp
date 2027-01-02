#include "shortcuts.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>

namespace {

/**
 * @details The only place with default keys, in ShortcutId order. `name` is the key in config.json, the
 * editor's object name and the {name} of a tooltip: never rename one, or the user's change is lost. The first of `keys` is the one the
 * Settings list shows, and a changed default there drops the users' changes of that action (ShortcutsFromJson()).
 * `also` adds the platform's other keys for a standard action (Alt+Backspace, Ctrl+Shift+Z...).
 */
const struct { const char *name; const char *label; const char *keys; QKeySequence::StandardKey also; } TABLE[SC_COUNT] = {
    { "undo",           QT_TRANSLATE_NOOP("Shortcuts", "Undo"),                       "Ctrl+Z", QKeySequence::Undo },
    { "redo",           QT_TRANSLATE_NOOP("Shortcuts", "Redo"),                       "Ctrl+Y", QKeySequence::Redo },
    { "closeAnimation", QT_TRANSLATE_NOOP("Shortcuts", "Close animation"),            "Ctrl+W", QKeySequence::UnknownKey },
    { "userManual",     QT_TRANSLATE_NOOP("Shortcuts", "User manual"),                "F1", QKeySequence::UnknownKey },
    { "brush",          QT_TRANSLATE_NOOP("Shortcuts", "Brush"),                      "B", QKeySequence::UnknownKey },
    { "eraser",         QT_TRANSLATE_NOOP("Shortcuts", "Eraser"),                     "E", QKeySequence::UnknownKey },
    { "deselectPixels", QT_TRANSLATE_NOOP("Shortcuts", "Deselect pixels"),            "Ctrl+D", QKeySequence::UnknownKey },
    { "delete",         QT_TRANSLATE_NOOP("Shortcuts", "Delete"),                     "Del; Cancel", QKeySequence::UnknownKey },
    { "cancel",         QT_TRANSLATE_NOOP("Shortcuts", "Cancel or leave a tool"),     "Esc", QKeySequence::UnknownKey },
    { "finish",         QT_TRANSLATE_NOOP("Shortcuts", "Finish drawing"),             "Enter; Return", QKeySequence::UnknownKey },
    { "dragSelection",  QT_TRANSLATE_NOOP("Shortcuts", "Drag the selection (hold)"),  "Space", QKeySequence::UnknownKey },
};

QKeySequence custom[SC_COUNT]; ///< the user's keys; empty = the default ones

/// @brief The tools where two held keys meet: a bit per tool, see HELD_TABLE.
enum HeldTool { ON_FIGURES = 1, ON_CURVES = 2, ON_BOXES = 4, PLASTIC_MOVE = 8, BRUSHES = 16 };

/**
 * @details As TABLE, in HeldKeyId order, with the default modifiers. Two actions of one tool must not have a
 * modifier in common: that keeps each IsHeld() test independent, and lets "edit" combine with "add".
 */
const struct { const char *name; const char *label; Qt::KeyboardModifiers keys; int tools; } HELD_TABLE[HK_COUNT] = {
    { "editPoints",          QT_TRANSLATE_NOOP("Shortcuts", "Edit vertices and points"),        Qt::ControlModifier, ON_FIGURES | ON_CURVES | ON_BOXES },
    { "addToSelection",      QT_TRANSLATE_NOOP("Shortcuts", "Add to the selection"),            Qt::ShiftModifier,   ON_FIGURES },
    { "removeFromSelection", QT_TRANSLATE_NOOP("Shortcuts", "Remove from the selection"),       Qt::AltModifier,     ON_FIGURES },
    { "deletePoint",         QT_TRANSLATE_NOOP("Shortcuts", "Delete a vertex or an IK chain"),  Qt::AltModifier,     0 },
    { "snap",                QT_TRANSLATE_NOOP("Shortcuts", "Fixed steps and proportions"),     Qt::ShiftModifier,   ON_BOXES },
    { "breakCurve",          QT_TRANSLATE_NOOP("Shortcuts", "Curve handle: make a corner"),     Qt::AltModifier,     ON_CURVES },
    { "keepShape",           QT_TRANSLATE_NOOP("Shortcuts", "Plastic Move: keep the shape"),    Qt::AltModifier,     PLASTIC_MOVE },
    { "rigidChain",          QT_TRANSLATE_NOOP("Shortcuts", "Plastic Move: move the chain"),    Qt::ControlModifier, PLASTIC_MOVE },
    { "brushSize",           QT_TRANSLATE_NOOP("Shortcuts", "Brush size"),                      Qt::ControlModifier, BRUSHES },
    { "brushOpacity",        QT_TRANSLATE_NOOP("Shortcuts", "Brush opacity"),                   Qt::AltModifier,     BRUSHES },
    { "morphChain",          QT_TRANSLATE_NOOP("Shortcuts", "Morph: link or move one vertex"),  Qt::ControlModifier, 0 },
};

/// @brief What a held key can be, in the order of the Settings boxes.
const Qt::KeyboardModifiers HELD_CHOICES[] = {
    Qt::ControlModifier, Qt::ShiftModifier, Qt::AltModifier,
    Qt::ControlModifier | Qt::ShiftModifier, Qt::ControlModifier | Qt::AltModifier, Qt::ShiftModifier | Qt::AltModifier,
    Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier };

Qt::KeyboardModifiers held_custom[HK_COUNT]; ///< the user's held keys; none = the default ones

struct Binding {
    int id;                   ///< the action, unused for a text
    QPointer<QObject> target; ///< null once deleted
    const char *property;     ///< the target's text property to keep right, nullptr to give it the keys
    QString text;             ///< that text with {name}s in place of keys
};
QList<Binding> bindings; ///< what BindShortcut() and BindShortcutTexts() were given

QString Label(int id)
{
    return QCoreApplication::translate("Shortcuts", TABLE[id].label);
}

QList<QKeySequence> DefaultKeys(int id)
{
    QList<QKeySequence> keys = QKeySequence::listFromString(TABLE[id].keys);
    for(const QKeySequence &key : QKeySequence::keyBindings(TABLE[id].also))
        if(!keys.contains(key)) // the same key twice in one QShortcut is ambiguous: it would never fire
            keys << key;
    return keys;
}

/// @details Choosing one of the default keys keeps the others (Return beside Enter).
QList<QKeySequence> KeysFor(int id, const QKeySequence &chosen)
{
    const QList<QKeySequence> defaults = DefaultKeys(id);
    return chosen.isEmpty() || defaults.contains(chosen) ? defaults : QList<QKeySequence>{ chosen };
}

/// @brief Another action that @p chosen (one key per action, empty = default) gives a key of @p id, or -1.
int ClashOf(int id, const QKeySequence *chosen)
{
    const QList<QKeySequence> keys = KeysFor(id, chosen[id]);
    for(int other = 0; other < SC_COUNT; other++)
        if(other != id)
            for(const QKeySequence &key : KeysFor(other, chosen[other]))
                if(keys.contains(key))
                    return other;
    return -1;
}

/// @brief A held key as the interface and config.json name it, such as "Ctrl+Shift".
QString HeldText(Qt::KeyboardModifiers keys)
{
    QStringList names;
    if(keys & Qt::ControlModifier) names << "Ctrl";
    if(keys & Qt::ShiftModifier)   names << "Shift";
    if(keys & Qt::AltModifier)     names << "Alt";
    return names.join('+');
}

Qt::KeyboardModifiers HeldFor(int id, Qt::KeyboardModifiers chosen)
{
    return chosen == Qt::NoModifier ? HELD_TABLE[id].keys : chosen;
}

/// @brief ClashOf() for held keys: an action of a common tool with a modifier of @p id, or -1.
int HeldClashOf(int id, const Qt::KeyboardModifiers *chosen)
{
    for(int other = 0; other < HK_COUNT; other++)
        if(other != id && (HELD_TABLE[id].tools & HELD_TABLE[other].tools)
                && (HeldFor(id, chosen[id]) & HeldFor(other, chosen[other])))
            return other;
    return -1;
}

/// @brief @p tip with each {name} of the two tables replaced by the action's key.
QString WithKeys(QString tip)
{
    const bool rich = Qt::mightBeRichText(tip);
    for(int id = 0; id < HK_COUNT; id++)
        tip.replace(QString("{%1}").arg(HELD_TABLE[id].name), HeldText(HeldFor(id, held_custom[id])));
    for(int id = 0; id < SC_COUNT; id++){
        const QString key = ShortcutKeys(id).first().toString(QKeySequence::NativeText);
        tip.replace(QString("{%1}").arg(TABLE[id].name), rich ? key.toHtmlEscaped() : key);
    }
    return tip;
}

void ApplyTo(const Binding &binding)
{
    const QList<QKeySequence> keys = ShortcutKeys(binding.id);
    if(binding.target && binding.property)
        binding.target->setProperty(binding.property, WithKeys(binding.text));
    else if(auto *shortcut = qobject_cast<QShortcut*>(binding.target))
        shortcut->setKeys(keys);
    else if(auto *action = qobject_cast<QAction*>(binding.target))
        action->setShortcuts(keys);
}

} // namespace

QList<QKeySequence> ShortcutKeys(int id)
{
    return KeysFor(id, custom[id]);
}

bool IsHeld(HeldKeyId id, Qt::KeyboardModifiers modifiers)
{
    const Qt::KeyboardModifiers keys = HeldFor(id, held_custom[id]);
    return (modifiers & keys) == keys;
}

/// @details Extra modifiers are allowed because Del, Esc, Enter and Space always worked with Ctrl or Shift
/// still held from a Ctrl+click on a vertex.
int ShortcutOf(const QKeyEvent *event)
{
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    int loose = -1;
    for(int id = 0; id < SC_COUNT; id++){
        for(const QKeySequence &key : ShortcutKeys(id)){
            const Qt::KeyboardModifiers wanted = key[0].keyboardModifiers() & ~Qt::KeypadModifier;
            if(key[0].key() != event->key())
                continue;
            if(wanted == held)
                return id;
            if((held & wanted) == wanted)
                loose = id;
        }
    }
    return loose;
}

void BindShortcut(ShortcutId id, QObject *target)
{
    bindings << Binding{ id, target, nullptr, QString() };
    ApplyTo(bindings.last());
}

/// @details All widgets and not one window's children: the panels of the Edit tab have no parent until shown.
void BindShortcutTexts()
{
    for(QWidget *widget : QApplication::allWidgets()){
        for(const char *property : { "toolTip", "text" }){
            const QString text = widget->property(property).toString();
            if(WithKeys(text) != text){
                bindings << Binding{ 0, widget, property, text };
                ApplyTo(bindings.last());
            }
        }
    }
}

QJsonObject ShortcutsToJson()
{
    QJsonObject saved;
    for(int id = 0; id < SC_COUNT; id++)
        if(!custom[id].isEmpty())
            saved.insert(TABLE[id].name, QJsonObject{
                { "key", custom[id].toString(QKeySequence::PortableText) },
                { "default", DefaultKeys(id).first().toString(QKeySequence::PortableText) } });
    for(int id = 0; id < HK_COUNT; id++)
        if(held_custom[id] != Qt::NoModifier)
            saved.insert(HELD_TABLE[id].name, QJsonObject{ { "key", HeldText(held_custom[id]) },
                                                           { "default", HeldText(HELD_TABLE[id].keys) } });
    return saved;
}

/**
 * @details config.json outlives an update of SAM, so a saved change can meet other defaults than the ones it
 * was made on. It is kept only if its action still exists with the same default key. A kept key that another
 * action now uses (a new action, or one whose default changed) goes back to its default too: two actions on
 * one key would both stop working. Each restart of the loop drops one change, so it ends.
 */
void ShortcutsFromJson(const QJsonObject &saved)
{
    for(int id = 0; id < SC_COUNT; id++){
        const QJsonObject entry = saved.value(TABLE[id].name).toObject();
        const QKeySequence key = QKeySequence::fromString(entry.value("key").toString(), QKeySequence::PortableText);
        const QString made_on = entry.value("default").toString();
        const bool fits = made_on == DefaultKeys(id).first().toString(QKeySequence::PortableText)
                          && key.count() == 1 && key[0].key() != Qt::Key_unknown; // one key: a canvas key has no second
        custom[id] = fits ? key : QKeySequence();
    }
    for(int id = 0; id < SC_COUNT; id++){
        if(!custom[id].isEmpty() && ClashOf(id, custom) >= 0){
            custom[id] = QKeySequence();
            id = -1; // its default may clash with a change checked before
        }
    }
    for(int id = 0; id < HK_COUNT; id++){ // the same for the held keys
        const QJsonObject entry = saved.value(HELD_TABLE[id].name).toObject();
        held_custom[id] = Qt::NoModifier;
        if(entry.value("default").toString() == HeldText(HELD_TABLE[id].keys))
            for(Qt::KeyboardModifiers keys : HELD_CHOICES)
                if(entry.value("key").toString() == HeldText(keys))
                    held_custom[id] = keys;
    }
    for(int id = 0; id < HK_COUNT; id++){
        if(held_custom[id] != Qt::NoModifier && HeldClashOf(id, held_custom) >= 0){
            held_custom[id] = Qt::NoModifier;
            id = -1;
        }
    }
    for(const Binding &binding : bindings)
        ApplyTo(binding);
}

ShortcutsPage::ShortcutsPage(QPushButton *ok, QWidget *parent) : QWidget(parent), ok_button(ok)
{
    const auto tr = [](const char *text){ return QCoreApplication::translate("Shortcuts", text); };
    QGroupBox *keys_box = new QGroupBox(tr("Keys")), *held_box = new QGroupBox(tr("Held with the mouse"));
    QFormLayout *form = new QFormLayout(keys_box), *held_form = new QFormLayout(held_box);
    for(int id = 0; id < SC_COUNT; id++){
        edits[id] = new QKeySequenceEdit(ShortcutKeys(id).first(), this);
        edits[id]->setObjectName(QString(TABLE[id].name) + "ShortcutEdit");
        edits[id]->setMaximumSequenceLength(1);
        connect(edits[id], &QKeySequenceEdit::keySequenceChanged, this, [this]{ Validate(); });
        form->addRow(Label(id), edits[id]);
    }
    for(int id = 0; id < HK_COUNT; id++){
        held_combos[id] = new QComboBox;
        held_combos[id]->setObjectName(QString(HELD_TABLE[id].name) + "ShortcutCombo");
        for(Qt::KeyboardModifiers keys : HELD_CHOICES)
            held_combos[id]->addItem(HeldText(keys), keys.toInt());
        held_combos[id]->setCurrentText(HeldText(HeldFor(id, held_custom[id])));
        connect(held_combos[id], &QComboBox::currentIndexChanged, this, [this]{ Validate(); });
        held_form->addRow(tr(HELD_TABLE[id].label), held_combos[id]);
    }
    clash_label = new QLabel;
    clash_label->setObjectName("shortcutClashLabel");
    QPushButton *reset = new QPushButton(tr("Reset to default"));
    reset->setObjectName("resetShortcutsBtn");
    reset->setAutoDefault(false);
    connect(reset, &QPushButton::clicked, this, [this]{
        for(int id = 0; id < SC_COUNT; id++)
            edits[id]->setKeySequence(DefaultKeys(id).first());
        for(int id = 0; id < HK_COUNT; id++)
            held_combos[id]->setCurrentText(HeldText(HELD_TABLE[id].keys));
    });
    QHBoxLayout *boxes = new QHBoxLayout;
    boxes->addWidget(keys_box);
    boxes->addWidget(held_box);
    QVBoxLayout *column = new QVBoxLayout(this);
    column->addLayout(boxes);
    column->addWidget(clash_label);
    column->addWidget(reset);
}

void ShortcutsPage::Validate()
{
    QKeySequence chosen[SC_COUNT];
    for(int id = 0; id < SC_COUNT; id++)
        chosen[id] = edits[id]->keySequence();
    QString clash;
    for(int id = 0; id < SC_COUNT && clash.isEmpty(); id++){
        const int other = ClashOf(id, chosen);
        if(other >= 0)
            clash = QCoreApplication::translate("Shortcuts", "\"%1\" and \"%2\" have the same key.").arg(Label(id), Label(other));
    }
    Qt::KeyboardModifiers held[HK_COUNT];
    for(int id = 0; id < HK_COUNT; id++)
        held[id] = Qt::KeyboardModifiers::fromInt(held_combos[id]->currentData().toInt());
    for(int id = 0; id < HK_COUNT && clash.isEmpty(); id++){
        const int other = HeldClashOf(id, held);
        if(other >= 0)
            clash = QCoreApplication::translate("Shortcuts", "\"%1\" and \"%2\" are used together and need different keys.")
                        .arg(QCoreApplication::translate("Shortcuts", HELD_TABLE[id].label),
                             QCoreApplication::translate("Shortcuts", HELD_TABLE[other].label));
    }
    clash_label->setText(clash);
    ok_button->setEnabled(clash.isEmpty());
}

void ShortcutsPage::Apply()
{
    for(int id = 0; id < SC_COUNT; id++){
        const QKeySequence chosen = edits[id]->keySequence();
        custom[id] = DefaultKeys(id).contains(chosen) ? QKeySequence() : chosen;
    }
    for(int id = 0; id < HK_COUNT; id++){
        const auto chosen = Qt::KeyboardModifiers::fromInt(held_combos[id]->currentData().toInt());
        held_custom[id] = chosen == HELD_TABLE[id].keys ? Qt::KeyboardModifiers() : chosen;
    }
    for(const Binding &binding : bindings)
        ApplyTo(binding);
}
