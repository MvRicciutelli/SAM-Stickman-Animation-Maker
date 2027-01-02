#include "controlserver.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QGroupBox>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSpinBox>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include "animation.h"
#include "frame.h"
#include "myview.h"
#include "StickFigure.h"

extern qint32 W;
extern qint32 H;
class ImageExport;
extern ImageExport *exporter; // mymainwindow.cpp: non-null while an image sequence renders

// QtGui's input injection, the same entry points QTest uses (qtestmouse.h, qtestkeyboard.h):
// the event goes through the window system path, so Qt updates its global button/modifier
// state and runs shortcuts and double-click detection exactly as for real input.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow *window, const QPointF &local, const QPointF &global,
                                      Qt::MouseButtons state, Qt::MouseButton button,
                                      QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow *w, QEvent::Type t, int k, Qt::KeyboardModifiers mods,
                                    const QString &text, bool autorep, ushort count);
QT_END_NAMESPACE

namespace {

/// @details "Class[3]": the 4th direct child of that class, the address of an unnamed object.
const QRegularExpression &ClassIndexPattern()
{
    static const QRegularExpression pattern(QStringLiteral("^([A-Za-z_][A-Za-z0-9_:]*)\\[(\\d+)\\]$"));
    return pattern;
}

/// @details A menu/button text as the user reads it: mnemonic '&' dropped, "&&" kept as '&'.
QString StripMnemonic(QString text)
{
    text.replace(QStringLiteral("&&"), QStringLiteral("\x01"));
    text.remove(QLatin1Char('&'));
    text.replace(QLatin1Char('\x01'), QLatin1Char('&'));
    return text;
}

/// @details Notices are one protocol line each: message box texts can hold newlines.
QString OneLine(QString text)
{
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.remove(QLatin1Char('\r'));
    return text;
}

/// @details `dialog text` values cross a line protocol: "\n" is a newline, "\\" a backslash.
QString EncodeText(QString text)
{
    text.replace(QStringLiteral("\\"), QStringLiteral("\\\\"));
    text.replace(QStringLiteral("\n"), QStringLiteral("\\n"));
    return text;
}

/// @details Inverse of EncodeText().
QString DecodeText(const QString &text)
{
    QString decoded;
    for(int i = 0; i < text.size(); i++){
        if(text[i] == QLatin1Char('\\') && i + 1 < text.size()){
            i++;
            decoded += text[i] == QLatin1Char('n') ? QChar(QLatin1Char('\n')) : text[i];
        } else {
            decoded += text[i];
        }
    }
    return decoded;
}

/// @details Scene coordinates with at most two decimals: recorded lines stay readable.
QString Num(double value)
{
    return QString::number(qRound(value * 100) / 100.0);
}

/// @details "shift+ctrl+alt+meta" (any order, empty = none) to modifiers.
Qt::KeyboardModifiers ParseModifiers(const QString &text, bool *ok)
{
    Qt::KeyboardModifiers modifiers;
    *ok = true;
    if(text.isEmpty() || text.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0)
        return modifiers;
    for(const QString &part : text.toLower().split(QLatin1Char('+'))){
        if(part == QLatin1String("shift")) modifiers |= Qt::ShiftModifier;
        else if(part == QLatin1String("ctrl")) modifiers |= Qt::ControlModifier;
        else if(part == QLatin1String("alt")) modifiers |= Qt::AltModifier;
        else if(part == QLatin1String("meta")) modifiers |= Qt::MetaModifier;
        else *ok = false;
    }
    return modifiers;
}

/// @details Inverse of ParseModifiers(); empty when there are none.
QString ModifiersText(Qt::KeyboardModifiers modifiers)
{
    QStringList parts;
    if(modifiers & Qt::ShiftModifier) parts << QStringLiteral("shift");
    if(modifiers & Qt::ControlModifier) parts << QStringLiteral("ctrl");
    if(modifiers & Qt::AltModifier) parts << QStringLiteral("alt");
    if(modifiers & Qt::MetaModifier) parts << QStringLiteral("meta");
    return parts.join(QLatin1Char('+'));
}

/// @details left/right/middle; *ok is false for anything else (it may be a modifier list).
Qt::MouseButton ParseButton(const QString &text, bool *ok)
{
    *ok = true;
    const QString name = text.toLower();
    if(name == QLatin1String("left")) return Qt::LeftButton;
    if(name == QLatin1String("right")) return Qt::RightButton;
    if(name == QLatin1String("middle")) return Qt::MiddleButton;
    *ok = false;
    return Qt::LeftButton;
}

/// @details Inverse of ParseButton().
QString ButtonText(Qt::MouseButton button)
{
    switch(button){
    case Qt::RightButton: return QStringLiteral("right");
    case Qt::MiddleButton: return QStringLiteral("middle");
    default: return QStringLiteral("left");
    }
}

/// @details The four Qt dialogs behind every QFileDialog::get*/QInputDialog::get*/
/// QColorDialog::getColor/QMessageBox:: call site: driven and recorded as one `dialog` line.
bool IsStandardDialog(const QWidget *widget)
{
    return qobject_cast<const QFileDialog *>(widget) || qobject_cast<const QInputDialog *>(widget)
        || qobject_cast<const QColorDialog *>(widget) || qobject_cast<const QMessageBox *>(widget);
}

/// @details The line edit of a spin box or a key editor, a combo box's popup list: the owner is the control.
bool IsCompoundPart(const QWidget *widget)
{
    for(const QWidget *parent = widget->parentWidget(); parent; parent = parent->parentWidget())
        if(qobject_cast<const QAbstractSpinBox *>(parent) || qobject_cast<const QComboBox *>(parent)
           || qobject_cast<const QKeySequenceEdit *>(parent))
            return true;
    return false;
}

/// @details Inside a modal dialog: its lines come after the click that opened it (see Echo()).
bool InModal(const QWidget *widget)
{
    const QWidget *top = widget->window();
    return qobject_cast<const QDialog *>(top) && top->isModal();
}

/// @details The visible popup menu an action is shown in, if any.
QMenu *VisiblePopupOf(QAction *action)
{
    for(QObject *owner : action->associatedObjects())
        if(auto *menu = qobject_cast<QMenu *>(owner); menu && menu->isVisible())
            return menu;
    return nullptr;
}

/// @details True for an entry of a free-standing popup (a context menu), whose choice is
/// recorded after the right-click that opened it; menu bar entries are openers themselves.
bool InContextMenu(QAction *action)
{
    for(QObject *owner : action->associatedObjects()){
        if(qobject_cast<QMenuBar *>(owner))
            return false;
        for(QObject *parent = owner; parent; parent = parent->parent())
            if(qobject_cast<QMenuBar *>(parent))
                return false;
    }
    return qobject_cast<QMenu *>(action->parent()) != nullptr;
}

/// @details QMessageBox::StandardButton names (Ok, Yes, No, Save, ...), registered by Q_FLAG.
QMetaEnum StandardButtonEnum()
{
    const QMetaObject &meta = QMessageBox::staticMetaObject;
    return meta.enumerator(meta.indexOfEnumerator("StandardButtons"));
}

/// @details Widgets `list widgets` reports: the ones a command can act on.
bool IsInteractive(const QWidget *widget)
{
    if(IsCompoundPart(widget) || qobject_cast<const QScrollBar *>(widget))
        return false;
    return qobject_cast<const QAbstractButton *>(widget) || qobject_cast<const QAbstractSlider *>(widget)
        || qobject_cast<const QAbstractSpinBox *>(widget) || qobject_cast<const QComboBox *>(widget)
        || qobject_cast<const QLineEdit *>(widget) || qobject_cast<const QAbstractItemView *>(widget)
        || qobject_cast<const QTabWidget *>(widget) || qobject_cast<const QKeySequenceEdit *>(widget)
        || (qobject_cast<const QGroupBox *>(widget) && static_cast<const QGroupBox *>(widget)->isCheckable());
}

/// @details The value `get` returns and `set` takes, as text.
QString ValueOf(QObject *object)
{
    const auto on_off = [](bool on){ return on ? QStringLiteral("on") : QStringLiteral("off"); };
    if(auto *action = qobject_cast<QAction *>(object))
        return action->isCheckable() ? on_off(action->isChecked()) : QString();
    if(auto *combo = qobject_cast<QComboBox *>(object))
        return QString::number(combo->currentIndex());
    if(auto *spin = qobject_cast<QSpinBox *>(object))
        return QString::number(spin->value());
    if(auto *spin = qobject_cast<QDoubleSpinBox *>(object))
        return QString::number(spin->value());
    if(auto *slider = qobject_cast<QAbstractSlider *>(object))
        return QString::number(slider->value());
    if(auto *edit = qobject_cast<QLineEdit *>(object))
        return edit->text();
    if(auto *keys = qobject_cast<QKeySequenceEdit *>(object))
        return keys->keySequence().toString(QKeySequence::PortableText);
    if(auto *label = qobject_cast<QLabel *>(object))
        return label->text();
    if(auto *button = qobject_cast<QAbstractButton *>(object))
        return button->isCheckable() ? on_off(button->isChecked()) : QString();
    if(auto *group = qobject_cast<QGroupBox *>(object))
        return group->isCheckable() ? on_off(group->isChecked()) : QString();
    if(auto *tabs = qobject_cast<QTabWidget *>(object))
        return QString::number(tabs->currentIndex());
    if(auto *bar = qobject_cast<QTabBar *>(object))
        return QString::number(bar->currentIndex());
    if(auto *items = qobject_cast<QAbstractItemView *>(object))
        return QString::number(items->currentIndex().row());
    return QString();
}

/// @details The visible label of a control, for `list` (combo: current text).
QString TextOf(QObject *object)
{
    if(auto *action = qobject_cast<QAction *>(object))
        return StripMnemonic(action->text());
    if(auto *button = qobject_cast<QAbstractButton *>(object))
        return StripMnemonic(button->text());
    if(auto *combo = qobject_cast<QComboBox *>(object))
        return combo->currentText();
    if(auto *tabs = qobject_cast<QTabWidget *>(object))
        return tabs->tabText(tabs->currentIndex());
    return object->property("toolTip").toString();
}

/// @details Matches one address segment below `scope`: a name, "Class[i]" or "@action text".
QList<QObject *> Children(QObject *scope, const QString &segment, bool recursive)
{
    QList<QObject *> found;
    const QRegularExpressionMatch match = ClassIndexPattern().match(segment);
    if(match.hasMatch()){
        const QByteArray class_name = match.captured(1).toLatin1();
        int wanted = match.captured(2).toInt();
        for(QObject *child : scope->children()){
            if(class_name == child->metaObject()->className() && wanted-- == 0){
                found << child;
                break;
            }
        }
        return found;
    }
    if(segment.startsWith(QLatin1Char('@'))){
        const QString text = segment.mid(1);
        for(QAction *action : scope->findChildren<QAction *>())
            if(StripMnemonic(action->text()) == text)
                found << action;
        return found;
    }
    return scope->findChildren<QObject *>(segment, recursive ? Qt::FindChildrenRecursively
                                                             : Qt::FindDirectChildrenOnly);
}

/// @details The text a synthetic key press carries, as a keyboard would: printable keys only.
QString KeyText(int key, Qt::KeyboardModifiers modifiers)
{
    if(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return QString();
    if(key == Qt::Key_Return || key == Qt::Key_Enter)
        return QStringLiteral("\r");
    if(key < 0x20 || key > 0x7e)
        return QString();
    const QString text = QString(QChar(key));
    return (modifiers & Qt::ShiftModifier) ? text : text.toLower();
}

} // namespace

/**
 * @details Installs the application-wide event filter (recorder, dialog watcher) and hooks
 * every widget already visible plus every QAction of the main window; widgets shown later are
 * hooked from their Show event. A headless instance nobody connects to within 30 s quits.
 */
ControlServer::ControlServer(QWidget *main_window, MyView *canvas, bool headless_mode, QObject *parent)
    : QObject(parent), window(main_window), view(canvas), headless(headless_mode),
      base_dir(QDir::currentPath())
{
    qApp->installEventFilter(this);
    for(QWidget *widget : window->findChildren<QWidget *>())
        if(widget->isVisible())
            Hook(widget);
    for(QAction *action : window->findChildren<QAction *>())
        HookAction(action);
    UpdateNativeDialogs();
    if(headless)
        QTimer::singleShot(30000, this, [this]{ if(!ever_connected) QCoreApplication::exit(0); });
}

/// @details Removes the event filter; the sockets go with the server (QObject children).
ControlServer::~ControlServer()
{
    qApp->removeEventFilter(this);
}

/// @details Per user, so two accounts on one machine never drive each other's SAM.
QString ControlServer::DefaultName()
{
    QString user = qEnvironmentVariable("USERNAME");
    if(user.isEmpty())
        user = qEnvironmentVariable("USER");
    user.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")));
    return QStringLiteral("sam-control-") + user;
}

/**
 * @details A name that answers belongs to another running SAM: left alone (the second GUI
 * simply runs without a server). One that does not answer may be a stale Unix socket file
 * left by a crash, which listen() would trip on: removed first (a no-op on Windows).
 * UserAccessOption keeps other users of a shared machine out.
 */
bool ControlServer::Listen(const QString &name)
{
    QLocalSocket probe;
    probe.connectToServer(name);
    if(probe.waitForConnected(200)){
        qWarning("samctl server %s is already served by another SAM", qPrintable(name));
        return false;
    }
    QLocalServer::removeServer(name);
    server = new QLocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if(!server->listen(name)){
        qWarning("samctl server %s: %s", qPrintable(name), qPrintable(server->errorString()));
        return false;
    }
    connect(server, &QLocalServer::newConnection, this, &ControlServer::OnNewConnection);
    return true;
}

/// @details See the header; Quote() is its inverse for one token.
QString ControlServer::Execute(const QString &line)
{
    const QStringList args = QProcess::splitCommand(line);
    if(args.isEmpty())
        return QStringLiteral("ok");
    executing++;
    const QString reply = Run(args);
    executing--;
    return reply;
}

/// @details splitCommand() reads three quotes in a row as one literal quote.
QString ControlServer::Quote(const QString &token)
{
    if(!token.isEmpty() && !token.contains(QLatin1Char(' ')) && !token.contains(QLatin1Char('"'))
            && !token.contains(QLatin1Char('\t')))
        return token;
    QString quoted = token;
    quoted.replace(QLatin1String("\""), QLatin1String("\"\"\""));
    return QLatin1Char('"') + quoted + QLatin1Char('"');
}

/**
 * @details The command table. Aliases are written as the commands a user would type (a queued
 * dialog answer plus the menu action), so they need no access to MyMainWindow's internals.
 */
QString ControlServer::Run(const QStringList &args)
{
    const QString command = args.value(0).toLower();
    const auto usage = [](const char *text){ return QStringLiteral("err usage: ") + QLatin1String(text); };

    if(command == QLatin1String("click"))
        return args.size() < 2 ? usage("click <target>") : Click(args[1]);
    if(command == QLatin1String("set"))
        return args.size() < 2 ? usage("set <target> <value>") : Set(args[1], args.value(2));
    if(command == QLatin1String("get"))
        return args.size() < 2 ? usage("get <target>") : Get(args[1]);
    if(command == QLatin1String("select") || command == QLatin1String("dblclick")
            || command == QLatin1String("rclick"))
        return ItemClick(args, command == QLatin1String("dblclick"), command == QLatin1String("rclick"));
    if(command == QLatin1String("mouse"))
        return Mouse(args);
    if(command == QLatin1String("wheel"))
        return Wheel(args);
    if(command == QLatin1String("grab"))
        return Grab(args);
    if(command == QLatin1String("key"))
        return Key(args);
    if(command == QLatin1String("dialog")){
        QWidget *modal = QApplication::activeModalWidget();
        if(!modal)
            return QStringLiteral("err no modal dialog is open");
        const QString error = ApplyDialog(modal, args.mid(1));
        return error.isEmpty() ? QStringLiteral("ok") : QStringLiteral("err ") + error;
    }
    if(command == QLatin1String("answer")){
        if(args.size() < 2)
            return usage("answer <dialog command>");
        answers.append(args.mid(1));
        return QStringLiteral("ok");
    }
    if(command == QLatin1String("list"))
        return List(args.value(1, QStringLiteral("widgets")).toLower());
    if(command == QLatin1String("state"))
        return QStringLiteral("ok ") + State();
    if(command == QLatin1String("wait"))
        return Wait();
    if(command == QLatin1String("cwd")){
        if(args.size() < 2)
            return QStringLiteral("ok ") + base_dir;
        const QDir dir(args[1]);
        if(!dir.exists())
            return QStringLiteral("err no directory ") + args[1];
        base_dir = dir.absolutePath();
        return QStringLiteral("ok");
    }
    if(command == QLatin1String("quit")){
        if(headless)
            QTimer::singleShot(0, qApp, []{ QCoreApplication::exit(0); });
        else if(current_client)
            QTimer::singleShot(0, current_client, &QLocalSocket::disconnectFromServer);
        return QStringLiteral("ok");
    }

    if(command == QLatin1String("undo"))
        return Click(QStringLiteral("undoBtn"));
    if(command == QLatin1String("redo"))
        return Click(QStringLiteral("redoBtn"));
    if(command == QLatin1String("new"))
        return Macro({{"answer", "button", "Yes"}, {"click", "actionNew_Blank_Animation"}});
    const QHash<QString, QString> file_actions = {
        {QStringLiteral("open"), QStringLiteral("actionload_animation")},
        {QStringLiteral("save"), QStringLiteral("actionsave_animation")},
        {QStringLiteral("import-figure"), QStringLiteral("actionload")},
        {QStringLiteral("export-images"), QStringLiteral("actionExport_as_image_sequence")},
    };
    if(file_actions.contains(command)){
        if(args.size() < 2)
            return QStringLiteral("err usage: ") + command + QStringLiteral(" <file>");
        QList<QStringList> steps = {{"answer", "file", args[1]}, {"click", file_actions[command]}};
        if(command == QLatin1String("export-images"))
            steps.append({"wait"});
        return Macro(steps);
    }
    if(command == QLatin1String("export-video")){
        if(args.size() < 2)
            return usage("export-video <file.mp4|avi|wmv|gif>");
        const QHash<QString, QString> format_buttons = {
            {QStringLiteral("mp4"), QStringLiteral("mp4RadioBtn")},
            {QStringLiteral("avi"), QStringLiteral("aviRadioButton")},
            {QStringLiteral("wmv"), QStringLiteral("vmwRadioBtn")},
            {QStringLiteral("gif"), QStringLiteral("gifRadioBtn")},
        };
        const QString format = QFileInfo(args[1]).suffix().toLower();
        if(!format_buttons.contains(format))
            return QStringLiteral("err export-video: the file must end in .mp4, .avi, .wmv or .gif");
        return Macro({{"click", "actionExport_video_using_FFMPEG"},
                      {"click", format_buttons[format]},
                      {"answer", "file", args[1]},
                      {"click", "selectFolderBtn"},
                      {"click", "exportVideoBtn"},
                      {"wait"}});
    }
    return QStringLiteral("err unknown command ") + Quote(args.value(0))
         + QStringLiteral(" (see docs/ARCH_CLI.md)");
}

/**
 * @details Runs alias steps in order and stops at the first error. A `click` that leaves a
 * queued answer unused opened no dialog (e.g. a message box came instead, or nothing): an
 * error, and the leftover answer is dropped so it cannot hit an unrelated later dialog.
 */
QString ControlServer::Macro(const QList<QStringList> &commands)
{
    answer_error.clear();
    for(const QStringList &step : commands){
        const QString reply = Run(step);
        if(reply.startsWith(QLatin1String("err"))){
            answers.clear();
            return reply;
        }
        if(step.first() != QLatin1String("click"))
            continue;
        if(!answer_error.isEmpty()){
            const QString error = answer_error;
            answer_error.clear();
            answers.clear();
            return QStringLiteral("err ") + error;
        }
        if(!answers.isEmpty()){
            answers.clear();
            return QStringLiteral("err no dialog appeared after clicking ") + step.value(1);
        }
    }
    return QStringLiteral("ok");
}

/**
 * @details Search order: the open popup, the open modal dialog, the main window, then the
 * other visible top-level windows (non-modal dialogs). The first of those with exactly one
 * match wins; several matches inside one of them is an error naming where they are.
 * After the first segment, a name matches at any depth, "Class[i]" only among direct children.
 */
QObject *ControlServer::Resolve(const QString &target, QString *error) const
{
    const QStringList segments = target.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if(segments.isEmpty()){
        *error = QStringLiteral("empty target");
        return nullptr;
    }
    QList<QWidget *> roots;
    const auto add = [&roots](QWidget *widget){ if(widget && !roots.contains(widget)) roots << widget; };
    add(QApplication::activePopupWidget());
    add(QApplication::activeModalWidget());
    add(window);
    for(QWidget *widget : QApplication::topLevelWidgets())
        if(widget->isVisible())
            add(widget);
    for(QWidget *root : roots){
        QList<QObject *> candidates = Children(root, segments[0], true);
        if(root->objectName() == segments[0])
            candidates.prepend(root);
        for(int i = 1; i < segments.size() && !candidates.isEmpty(); i++){
            const bool recursive = !ClassIndexPattern().match(segments[i]).hasMatch();
            QList<QObject *> next;
            for(QObject *candidate : candidates)
                for(QObject *child : Children(candidate, segments[i], recursive))
                    if(!next.contains(child))
                        next << child;
            candidates = next;
        }
        if(candidates.size() == 1)
            return candidates.first();
        if(candidates.size() > 1){
            QStringList owners;
            for(QObject *candidate : candidates)
                owners << (candidate->parent() ? candidate->parent()->objectName() : QString());
            *error = target + QStringLiteral(" is ambiguous, ") + QString::number(candidates.size())
                   + QStringLiteral(" matches inside: ") + owners.join(QStringLiteral(", "))
                   + QStringLiteral(" (qualify it as parent/name)");
            return nullptr;
        }
    }
    *error = QStringLiteral("nothing named ") + target + QStringLiteral(" (try: list)");
    return nullptr;
}

/**
 * @details The shortest address Resolve() maps back to `object`: its name when unique, else
 * its parent's address plus its name, or plus "Class[i]" when it has none. An unnamed action is
 * "@text". ponytail: one Resolve() per ancestor; fine per recorded action, the slow part of `list`.
 */
QString ControlServer::PathOf(QObject *object) const
{
    if(auto *action = qobject_cast<QAction *>(object); action && action->objectName().isEmpty())
        return QLatin1Char('@') + StripMnemonic(action->text());
    QString error;
    if(!object->objectName().isEmpty() && Resolve(object->objectName(), &error) == object)
        return object->objectName();
    QObject *parent = object->parent();
    QString segment = object->objectName();
    if(segment.isEmpty()){
        const char *class_name = object->metaObject()->className();
        int index = 0;
        if(parent){
            for(QObject *sibling : parent->children()){
                if(sibling == object)
                    break;
                if(qstrcmp(sibling->metaObject()->className(), class_name) == 0)
                    index++;
            }
        }
        segment = QLatin1String(class_name) + QLatin1Char('[') + QString::number(index) + QLatin1Char(']');
    }
    return parent ? PathOf(parent) + QLatin1Char('/') + segment : segment;
}

/**
 * @details A button is clicked (QAbstractButton::click(): pressed/released/clicked, toggling
 * a checkable one), an action triggered. A menu's aboutToShow runs first, as when the user
 * opens it, because that is where entries get hidden or disabled (the Selection menu): an
 * entry the user could not pick is refused, which is also how the Windows-only export entries
 * answer on Linux. An entry of an open popup is chosen with the keyboard, so the popup's own
 * exec() returns it. Any other widget gets a real click in its middle.
 */
QString ControlServer::Click(const QString &target)
{
    QString error;
    QObject *object = Resolve(target, &error);
    if(!object)
        return QStringLiteral("err ") + error;
    if(auto *action = qobject_cast<QAction *>(object)){
        for(QObject *owner : action->associatedObjects())
            if(auto *menu = qobject_cast<QMenu *>(owner); menu && !menu->isVisible())
                emit menu->aboutToShow();
        if(!action->isVisible() || !action->isEnabled())
            return QStringLiteral("err ") + target + QStringLiteral(" is not available");
        if(QMenu *popup = VisiblePopupOf(action)){
            popup->setActiveAction(action);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QCoreApplication::sendEvent(popup, &press);
            return QStringLiteral("ok");
        }
        action->trigger();
        return QStringLiteral("ok");
    }
    auto *widget = qobject_cast<QWidget *>(object);
    if(!widget)
        return QStringLiteral("err ") + target + QStringLiteral(" is not clickable");
    if(!widget->isEnabled())
        return QStringLiteral("err ") + target + QStringLiteral(" is disabled");
    if(auto *button = qobject_cast<QAbstractButton *>(widget)){
        button->click();
        return QStringLiteral("ok");
    }
    const QPointF middle = QRectF(widget->rect()).center();
    if(!SendMouse(widget, middle, QEvent::MouseButtonPress, Qt::LeftButton, {}, false, &error)
            || !SendMouse(widget, middle, QEvent::MouseButtonRelease, Qt::LeftButton, {}, false, &error))
        return QStringLiteral("err ") + error;
    return QStringLiteral("ok");
}

/**
 * @details Sets a control the way its user-only signals report it, so the handlers that
 * commit on those signals run: a slider goes down, moves and comes back up (sliderPressed
 * is where gestures StoreUndo(), sliderReleased where they commit); a spin box or line edit
 * also emits editingFinished; a combo box emits activated. A checkable button takes on/off
 * and is clicked only when that changes it.
 */
QString ControlServer::Set(const QString &target, const QString &value)
{
    QString error;
    QObject *object = Resolve(target, &error);
    if(!object)
        return QStringLiteral("err ") + error;
    const QString lower = value.toLower();
    const bool on = lower == QLatin1String("on") || lower == QLatin1String("true") || lower == QLatin1String("1");
    const bool on_off = on || lower == QLatin1String("off") || lower == QLatin1String("false")
                     || lower == QLatin1String("0");
    if(auto *action = qobject_cast<QAction *>(object)){
        if(!action->isCheckable() || !on_off)
            return QStringLiteral("err set on an action takes on/off and a checkable action");
        return action->isChecked() == on ? QStringLiteral("ok") : Click(target);
    }
    auto *widget = qobject_cast<QWidget *>(object);
    if(!widget)
        return QStringLiteral("err ") + target + QStringLiteral(" has no value");
    if(!widget->isEnabled())
        return QStringLiteral("err ") + target + QStringLiteral(" is disabled");
    bool number = false;
    const int integer = value.toInt(&number);
    const auto not_a_number = [&]{ return QStringLiteral("err ") + target + QStringLiteral(" takes a number"); };
    if(auto *combo = qobject_cast<QComboBox *>(widget)){
        const int index = number ? integer : combo->findText(value);
        if(index < 0 || index >= combo->count())
            return QStringLiteral("err no item ") + Quote(value) + QStringLiteral(" in ") + target;
        combo->setCurrentIndex(index);
        emit combo->activated(index);
        emit combo->textActivated(combo->itemText(index));
        return QStringLiteral("ok");
    }
    if(auto *spin = qobject_cast<QSpinBox *>(widget)){
        if(!number)
            return not_a_number();
        spin->setValue(integer);
        emit spin->editingFinished();
        return QStringLiteral("ok");
    }
    if(auto *spin = qobject_cast<QDoubleSpinBox *>(widget)){
        const double real = value.toDouble(&number);
        if(!number)
            return not_a_number();
        spin->setValue(real);
        emit spin->editingFinished();
        return QStringLiteral("ok");
    }
    if(auto *slider = qobject_cast<QAbstractSlider *>(widget)){
        if(!number)
            return not_a_number();
        slider->setSliderDown(true);
        slider->setValue(integer);
        slider->setSliderDown(false);
        return QStringLiteral("ok");
    }
    if(auto *edit = qobject_cast<QLineEdit *>(widget)){
        edit->setText(value);
        emit edit->textEdited(value);
        emit edit->editingFinished();
        return QStringLiteral("ok");
    }
    if(auto *keys = qobject_cast<QKeySequenceEdit *>(widget)){
        const QKeySequence key = QKeySequence::fromString(value, QKeySequence::PortableText);
        if(key.count() != 1 || key[0].key() == Qt::Key_unknown)
            return QStringLiteral("err ") + target + QStringLiteral(" takes one key, such as Ctrl+U");
        keys->setKeySequence(key);
        return QStringLiteral("ok");
    }
    if(auto *tabs = qobject_cast<QTabWidget *>(widget)){
        if(!number || integer < 0 || integer >= tabs->count())
            return QStringLiteral("err no tab ") + value + QStringLiteral(" in ") + target;
        tabs->setCurrentIndex(integer);
        return QStringLiteral("ok");
    }
    if(auto *bar = qobject_cast<QTabBar *>(widget)){
        if(!number || integer < 0 || integer >= bar->count())
            return QStringLiteral("err no tab ") + value + QStringLiteral(" in ") + target;
        bar->setCurrentIndex(integer);
        return QStringLiteral("ok");
    }
    if(auto *button = qobject_cast<QAbstractButton *>(widget); button && button->isCheckable()){
        if(!on_off)
            return QStringLiteral("err ") + target + QStringLiteral(" takes on or off");
        if(button->isChecked() != on)
            button->click();
        return QStringLiteral("ok");
    }
    if(auto *group = qobject_cast<QGroupBox *>(widget); group && group->isCheckable()){
        if(!on_off)
            return QStringLiteral("err ") + target + QStringLiteral(" takes on or off");
        if(group->isChecked() != on){
            group->setChecked(on); // emits toggled, as the user's click does
            emit group->clicked(on);
        }
        return QStringLiteral("ok");
    }
    if(qobject_cast<QAbstractItemView *>(widget))
        return QStringLiteral("err ") + target + QStringLiteral(" is a list: use select <list> <row>");
    return QStringLiteral("err cannot set a ") + QLatin1String(widget->metaObject()->className());
}

/// @details Value as ValueOf() reports it.
QString ControlServer::Get(const QString &target)
{
    QString error;
    QObject *object = Resolve(target, &error);
    if(!object)
        return QStringLiteral("err ") + error;
    return QStringLiteral("ok ") + ValueOf(object);
}

/**
 * @details `select <list> <row> [mods]`, `dblclick <list> <row> [mods]`, `rclick <target>
 * [row] [mods]`: a real click on the row (scrolled into view first), so selection modes,
 * shift-extended blocks and context menus behave as for the user. `dblclick` is the SECOND
 * click of a double-click, as recorded: a select on the same row must come before it.
 */
QString ControlServer::ItemClick(const QStringList &args, bool double_click, bool right)
{
    if(args.size() < (right ? 2 : 3))
        return QStringLiteral("err usage: ") + args[0]
             + (right ? QStringLiteral(" <target> [row] [mods]") : QStringLiteral(" <list> <row> [mods]"));
    QString error;
    auto *widget = qobject_cast<QWidget *>(Resolve(args[1], &error));
    if(!widget)
        return QStringLiteral("err ") + (error.isEmpty() ? args[1] + QStringLiteral(" is not a widget") : error);
    QWidget *receiver = widget;
    QPointF point = QRectF(widget->rect()).center();
    int next = 2;
    bool has_row = false;
    const int row = args.value(2).toInt(&has_row);
    if(auto *items = qobject_cast<QAbstractItemView *>(widget); items && has_row){
        next = 3;
        const QModelIndex index = items->model()->index(row, 0, items->rootIndex());
        if(!index.isValid())
            return QStringLiteral("err ") + args[1] + QStringLiteral(" has no row ") + args[2];
        items->scrollTo(index);
        receiver = items->viewport();
        point = QRectF(items->visualRect(index)).center();
    } else if(!right){
        return QStringLiteral("err ") + args[1] + QStringLiteral(" is not a list, or no row given");
    }
    bool ok = false;
    const Qt::KeyboardModifiers modifiers = ParseModifiers(args.value(next), &ok);
    if(!ok)
        return QStringLiteral("err bad modifiers ") + args.value(next) + QStringLiteral(" (shift+ctrl+alt+meta)");
    const Qt::MouseButton button = right ? Qt::RightButton : Qt::LeftButton;
    if(!SendMouse(receiver, point, QEvent::MouseButtonPress, button, modifiers, double_click, &error)
            || !SendMouse(receiver, point, QEvent::MouseButtonRelease, button, modifiers, false, &error))
        return QStringLiteral("err ") + error;
    return QStringLiteral("ok");
}

/**
 * @details `mouse press|move|release|click|dblclick <x> <y> [left|right|middle] [mods]` in
 * canvas scene coordinates. A point outside the visible part of the canvas is scrolled into
 * view first (view navigation only, nothing a render or the undo stack sees). `dblclick` is
 * the second click of a double-click, as recorded (see ItemClick()).
 */
QString ControlServer::Mouse(const QStringList &args)
{
    if(args.size() < 4)
        return QStringLiteral("err usage: mouse press|move|release|click|dblclick <x> <y> [left|right|middle] [mods]");
    const QString kind = args[1].toLower();
    bool x_ok = false;
    bool y_ok = false;
    const QPointF scene(args[2].toDouble(&x_ok), args[3].toDouble(&y_ok));
    if(!x_ok || !y_ok)
        return QStringLiteral("err mouse: x and y must be numbers");
    int next = 4;
    bool ok = false;
    Qt::MouseButton button = ParseButton(args.value(next), &ok);
    if(ok)
        next++;
    const Qt::KeyboardModifiers modifiers = ParseModifiers(args.value(next), &ok);
    if(!ok)
        return QStringLiteral("err bad modifiers ") + args.value(next) + QStringLiteral(" (shift+ctrl+alt+meta)");
    QList<QEvent::Type> types;
    if(kind == QLatin1String("press")) types = {QEvent::MouseButtonPress};
    else if(kind == QLatin1String("release")) types = {QEvent::MouseButtonRelease};
    else if(kind == QLatin1String("move")) types = {QEvent::MouseMove};
    else if(kind == QLatin1String("click") || kind == QLatin1String("dblclick"))
        types = {QEvent::MouseButtonPress, QEvent::MouseButtonRelease};
    else
        return QStringLiteral("err mouse: unknown action ") + args[1];

    QPointF local = view->viewportTransform().map(scene);
    if(!QRectF(view->viewport()->rect()).contains(local)){
        view->ensureVisible(QRectF(scene, QSizeF(1, 1)), 0, 0);
        local = view->viewportTransform().map(scene);
        if(!QRectF(view->viewport()->rect()).contains(local))
            return QStringLiteral("err mouse: the point is outside the canvas view");
    }
    QString error;
    for(QEvent::Type type : types){
        const bool second_click = kind == QLatin1String("dblclick") && type == QEvent::MouseButtonPress;
        if(!SendMouse(view->viewport(), local, type, type == QEvent::MouseMove ? Qt::NoButton : button,
                      modifiers, second_click, &error))
            return QStringLiteral("err ") + error;
    }
    return QStringLiteral("ok");
}

/**
 * @details `grab <file.png> [x y w h]` saves the canvas as shown, or only the scene rectangle
 * x y w h of it (scrolled into view first); `grab <file.png> <target> [x y w h]` saves a widget, or
 * that rectangle of it in widget pixels. Handles and overlays are included, as the user sees them:
 * it makes the manual's tool pictures.
 */
QString ControlServer::Grab(const QStringList &args)
{
    const bool widget_form = args.size() == 3 || args.size() == 7;
    if(args.size() < 2 || args.size() > 7 || args.size() == 4 || args.size() == 5)
        return QStringLiteral("err usage: grab <file.png> [target] [x y w h]");
    QList<double> values;
    for(int i = widget_form ? 3 : 2; i < args.size(); i++){
        bool ok = false;
        values.append(args[i].toDouble(&ok));
        if(!ok)
            return QStringLiteral("err grab: x y w h must be numbers");
    }
    QPixmap image;
    if(widget_form){
        QString error;
        auto *widget = qobject_cast<QWidget *>(Resolve(args[2], &error));
        if(!widget)
            return QStringLiteral("err ") + (error.isEmpty() ? args[2] + QStringLiteral(" is not a widget") : error);
        image = values.isEmpty() ? widget->grab()
                                 : widget->grab(QRectF(values[0], values[1], values[2], values[3]).toAlignedRect());
    }
    else if(!values.isEmpty()){
        const QRectF scene(values[0], values[1], values[2], values[3]);
        view->ensureVisible(scene, 0, 0);
        const QRect area = view->viewportTransform().mapRect(scene).toAlignedRect()
                         & view->viewport()->rect();
        if(area.isEmpty())
            return QStringLiteral("err grab: the rectangle is outside the canvas view");
        image = view->viewport()->grab(area);
    }
    else
        image = view->viewport()->grab();
    if(!image.save(QDir(base_dir).absoluteFilePath(args[1]), "PNG"))
        return QStringLiteral("err grab: cannot write ") + args[1];
    return QStringLiteral("ok");
}

/// @details `wheel <x> <y> <delta> [mods]`: delta in eighths of a degree (120 = one notch).
QString ControlServer::Wheel(const QStringList &args)
{
    bool x_ok = false;
    bool y_ok = false;
    bool delta_ok = false;
    const QPointF scene(args.value(1).toDouble(&x_ok), args.value(2).toDouble(&y_ok));
    const int delta = args.value(3).toInt(&delta_ok);
    if(!x_ok || !y_ok || !delta_ok)
        return QStringLiteral("err usage: wheel <x> <y> <delta> [mods]");
    bool ok = false;
    const Qt::KeyboardModifiers modifiers = ParseModifiers(args.value(4), &ok);
    if(!ok)
        return QStringLiteral("err bad modifiers ") + args.value(4);
    const QPointF local = view->viewportTransform().map(scene);
    QWheelEvent wheel(local, view->viewport()->mapToGlobal(local), QPoint(), QPoint(0, delta),
                      synthetic_buttons, modifiers, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(view->viewport(), &wheel);
    return QStringLiteral("ok");
}

/**
 * @details `key <sequence> [target]` (QKeySequence portable text, e.g. Delete, Ctrl+Z,
 * "Ctrl+C, Ctrl+V"): pressed and released on the target (the canvas by default) through the
 * window system, so shortcuts fire as from the keyboard. The target's window is activated
 * first: window shortcuts need an active window.
 */
QString ControlServer::Key(const QStringList &args)
{
    if(args.size() < 2)
        return QStringLiteral("err usage: key <sequence> [target]");
    const QKeySequence sequence = QKeySequence::fromString(args[1], QKeySequence::PortableText);
    if(sequence.isEmpty())
        return QStringLiteral("err not a key sequence: ") + args[1];
    QWidget *target = view;
    if(args.size() > 2){
        QString error;
        target = qobject_cast<QWidget *>(Resolve(args[2], &error));
        if(!target)
            return QStringLiteral("err ") + (error.isEmpty() ? args[2] + QStringLiteral(" is not a widget") : error);
    }
    QWidget *top = target->window();
    if(!top->isActiveWindow()){
        top->activateWindow();
        QCoreApplication::processEvents();
    }
    target->setFocus(Qt::OtherFocusReason);
    QWindow *handle = top->windowHandle();
    if(!handle || !top->isVisible())
        return QStringLiteral("err ") + args.value(2, QStringLiteral("the canvas")) + QStringLiteral(" is not visible");
    for(int i = 0; i < sequence.count(); i++){
        const int key = sequence[i].key();
        const Qt::KeyboardModifiers modifiers = sequence[i].keyboardModifiers();
        const QString text = KeyText(key, modifiers);
        qt_handleKeyEvent(handle, QEvent::KeyPress, key, modifiers, text, false, 1);
        qt_handleKeyEvent(handle, QEvent::KeyRelease, key, modifiers, text, false, 1);
    }
    return QStringLiteral("ok");
}

/**
 * @details Acts on an open dialog: accept, reject, button <StandardButton name or text>,
 * file <path> [file type], files <path>..., text <s>, int <n>, double <x>, color <#[aa]rrggbb>.
 * File paths are relative to the client's directory (`cwd`). The file name goes into the
 * dialog's name field and done(Accepted) closes it: that skips accept()'s overwrite
 * question, as the user already chose the file. Returns an empty string on success.
 */
QString ControlServer::ApplyDialog(QWidget *widget, const QStringList &sub)
{
    auto *dialog = qobject_cast<QDialog *>(widget);
    if(!dialog)
        return QStringLiteral("the open modal window is not a dialog");
    const QString what = sub.value(0).toLower();
    if(what == QLatin1String("accept")){
        if(auto *box = qobject_cast<QMessageBox *>(dialog)){
            QAbstractButton *button = box->defaultButton();
            for(QAbstractButton *candidate : box->buttons()){
                const QMessageBox::ButtonRole role = box->buttonRole(candidate);
                if(!button && (role == QMessageBox::AcceptRole || role == QMessageBox::YesRole))
                    button = candidate;
            }
            if(button){
                button->click();
                return QString();
            }
        }
        dialog->accept();
        return QString();
    }
    if(what == QLatin1String("reject")){
        dialog->reject();
        return QString();
    }
    if(what == QLatin1String("button")){
        if(sub.size() < 2)
            return QStringLiteral("usage: dialog button <name or text>");
        QAbstractButton *button = nullptr;
        if(auto *box = qobject_cast<QMessageBox *>(dialog)){
            bool known = false;
            const int standard = StandardButtonEnum().keyToValue(sub[1].toLatin1().constData(), &known);
            if(known)
                button = box->button(QMessageBox::StandardButton(standard));
        }
        for(QAbstractButton *candidate : dialog->findChildren<QAbstractButton *>())
            if(!button && candidate->isVisible() && StripMnemonic(candidate->text()) == sub[1])
                button = candidate;
        if(!button)
            return QStringLiteral("the dialog has no button ") + sub[1];
        button->click();
        return QString();
    }
    if(what == QLatin1String("file") || what == QLatin1String("files")){
        auto *files = qobject_cast<QFileDialog *>(dialog);
        if(!files)
            return QStringLiteral("the open dialog is not a file dialog but a ")
                 + QLatin1String(dialog->metaObject()->className());
        QStringList paths = sub.mid(1);
        QString type;
        if(what == QLatin1String("file") && paths.size() > 1){
            type = paths[1];
            paths = {paths[0]};
        }
        if(paths.isEmpty())
            return QStringLiteral("usage: dialog file <path> [file type] | dialog files <path>...");
        for(QString &path : paths)
            path = QDir::cleanPath(QDir(base_dir).absoluteFilePath(path));
        if(!type.isEmpty()){
            QString match;
            for(const QString &filter : files->nameFilters())
                if(match.isEmpty() && filter.contains(type, Qt::CaseInsensitive))
                    match = filter;
            if(match.isEmpty())
                return QStringLiteral("no file type matching ") + type + QStringLiteral(" in: ")
                     + files->nameFilters().join(QStringLiteral("; "));
            files->selectNameFilter(match);
        }
        auto *name_field = files->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
        if(!name_field)
            return QStringLiteral("the file dialog has no name field (a native dialog?)");
        files->setDirectory(QFileInfo(paths[0]).absolutePath());
        QStringList names;
        for(const QString &path : paths)
            names << QFileInfo(path).fileName();
        name_field->setText(names.size() == 1 ? names[0]
                                              : QLatin1Char('"') + names.join(QStringLiteral("\" \"")) + QLatin1Char('"'));
        dialog->done(QDialog::Accepted);
        return QString();
    }
    if(what == QLatin1String("text") || what == QLatin1String("int") || what == QLatin1String("double")){
        auto *input = qobject_cast<QInputDialog *>(dialog);
        if(!input)
            return QStringLiteral("the open dialog is not an input dialog but a ")
                 + QLatin1String(dialog->metaObject()->className());
        bool number = true;
        if(what == QLatin1String("text"))
            input->setTextValue(DecodeText(sub.value(1)));
        else if(what == QLatin1String("int"))
            input->setIntValue(sub.value(1).toInt(&number));
        else
            input->setDoubleValue(sub.value(1).toDouble(&number));
        if(!number)
            return QStringLiteral("dialog ") + what + QStringLiteral(" takes a number");
        dialog->done(QDialog::Accepted);
        return QString();
    }
    if(what == QLatin1String("color")){
        auto *colors = qobject_cast<QColorDialog *>(dialog);
        if(!colors)
            return QStringLiteral("the open dialog is not a color dialog");
        const QColor color = QColor::fromString(sub.value(1));
        if(!color.isValid())
            return QStringLiteral("not a color: ") + sub.value(1) + QStringLiteral(" (#rrggbb or #aarrggbb)");
        colors->setCurrentColor(color);
        dialog->done(QDialog::Accepted);
        return QString();
    }
    return QStringLiteral("unknown dialog command ") + Quote(sub.value(0))
         + QStringLiteral(" (accept, reject, button, file, files, text, int, double, color)");
}

/**
 * @details `list [widgets|all|actions|dialog]` as one JSON array of {target, class, enabled,
 * visible, value, text}: `widgets` the visible controls, `all` hidden ones too (other tabs),
 * `actions` the menu entries, `dialog` the controls of the open dialog or popup.
 */
QString ControlServer::List(const QString &scope)
{
    QList<QObject *> objects;
    if(scope == QLatin1String("actions")){
        for(QAction *action : window->findChildren<QAction *>())
            if(!action->isSeparator() && !action->menu())
                objects << action;
    } else if(scope == QLatin1String("dialog")){
        QWidget *open = QApplication::activePopupWidget();
        if(!open)
            open = QApplication::activeModalWidget();
        if(!open)
            return QStringLiteral("err no dialog or popup is open");
        for(QWidget *widget : open->findChildren<QWidget *>())
            if(IsInteractive(widget) && widget->isVisible())
                objects << widget;
        for(QAction *action : open->actions())
            if(!action->isSeparator())
                objects << action;
    } else if(scope == QLatin1String("widgets") || scope == QLatin1String("all")){
        QList<QWidget *> tops = {window};
        for(QWidget *top : QApplication::topLevelWidgets())
            if(top != window && top->isVisible())
                tops << top;
        for(QWidget *top : tops)
            for(QWidget *widget : top->findChildren<QWidget *>())
                if(IsInteractive(widget) && (scope == QLatin1String("all") || widget->isVisible())
                        && !objects.contains(widget))
                    objects << widget;
    } else {
        return QStringLiteral("err usage: list [widgets|all|actions|dialog]");
    }
    QJsonArray rows;
    for(QObject *object : objects){
        const auto *widget = qobject_cast<QWidget *>(object);
        const auto *action = qobject_cast<QAction *>(object);
        rows.append(QJsonObject{
            {QStringLiteral("target"), PathOf(object)},
            {QStringLiteral("class"), QLatin1String(object->metaObject()->className())},
            {QStringLiteral("enabled"), widget ? widget->isEnabled() : action->isEnabled()},
            {QStringLiteral("visible"), widget ? widget->isVisible() : action->isVisible()},
            {QStringLiteral("value"), ValueOf(object)},
            {QStringLiteral("text"), TextOf(object)},
        });
    }
    return QStringLiteral("ok ") + QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

/// @details The document at a glance, as JSON: what a script checks after editing.
QString ControlServer::State() const
{
    const Animation *animation = view->my_animation;
    QJsonArray layers;
    if(Frame *frame = animation->current_frame){
        for(StickFigure *figure : frame->stick_figures)
            layers.append(QJsonObject{{QStringLiteral("name"), figure->name},
                                      {QStringLiteral("sticks"), figure->stick_list.size()}});
    }
    const QJsonObject state{
        {QStringLiteral("frames"), animation->frame_list.size()},
        {QStringLiteral("current_frame"), animation->frame_list.indexOf(animation->current_frame)},
        {QStringLiteral("layers"), layers},
        {QStringLiteral("path"), view->active_document->path},
        {QStringLiteral("animations"), view->documents.size()},
        {QStringLiteral("active_animation"), view->documents.indexOf(view->active_document)},
        {QStringLiteral("width"), W},
        {QStringLiteral("height"), H},
        {QStringLiteral("undo_index"), view->undo_stack->index()},
        {QStringLiteral("undo_count"), view->undo_stack->count()},
    };
    return QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
}

/// @details Exports run on a thread, then maybe an encoder process: true while either does.
bool ControlServer::Busy() const
{
    if(exporter)
        return true;
    for(QProcess *process : window->findChildren<QProcess *>())
        if(process->state() != QProcess::NotRunning)
            return true;
    return false;
}

/// @details Returns once Busy() is false, keeping the GUI (and the socket) responsive.
QString ControlServer::Wait()
{
    while(Busy()){
        QEventLoop loop;
        QTimer::singleShot(50, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return QStringLiteral("ok");
}

/**
 * @details One synthetic mouse event at `local` (in `widget` coordinates), delivered through
 * the widget's window like real input: the widget must be on screen, and whatever is on top
 * of that point (a modal dialog, an overlay) gets it, as it would get the user's click. The
 * timestamps keep separate clicks more than a double-click interval apart, and a
 * `double_click` press within it, so Qt's own double-click detection decides.
 */
bool ControlServer::SendMouse(QWidget *widget, const QPointF &local, int type, Qt::MouseButton button,
                              Qt::KeyboardModifiers modifiers, bool double_click, QString *error)
{
    QWidget *top = widget->window();
    QWindow *handle = top->windowHandle();
    if(!widget->isVisible() || !handle){
        *error = (widget->objectName().isEmpty() ? QLatin1String(widget->metaObject()->className())
                                                 : widget->objectName())
               + QStringLiteral(" is not visible (switch to its tab first)");
        return false;
    }
    const auto event_type = QEvent::Type(type);
    if(event_type == QEvent::MouseButtonPress){
        synthetic_buttons |= button;
        synthetic_time += double_click ? 1 : QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1;
    } else {
        if(event_type == QEvent::MouseButtonRelease)
            synthetic_buttons &= ~button;
        synthetic_time += 1;
    }
    const QPointF in_window = widget->mapTo(top, local);
    qt_handleMouseEvent(handle, in_window, handle->mapToGlobal(in_window), synthetic_buttons,
                        event_type == QEvent::MouseMove ? Qt::NoButton : button, event_type,
                        modifiers, synthetic_time);
    return true;
}

/**
 * @details Connects the recorder to the user-only signal of one control, once (a dynamic
 * property marks it). Standard dialogs are recorded as a whole when they close
 * (RecordDialog()); the parts of compound widgets through their owner; scroll bars not at
 * all (scrolling is navigation). The value-changed hooks of sliders and spin boxes only
 * count changes made with the control focused or under the mouse.
 */
void ControlServer::Hook(QWidget *widget)
{
    if(widget->property("samctl_hooked").toBool())
        return;
    widget->setProperty("samctl_hooked", true);
    if(IsStandardDialog(widget->window())){
        if(widget->isWindow())
            connect(static_cast<QDialog *>(widget), &QDialog::finished, this,
                    [this, widget](int result){ RecordDialog(widget, result); });
        return;
    }
    if(IsCompoundPart(widget) || qobject_cast<QScrollBar *>(widget))
        return;
    const auto path = [this, widget]{ return Quote(PathOf(widget)); };
    if(auto *button = qobject_cast<QAbstractButton *>(widget)){
        connect(button, &QAbstractButton::clicked, this, [=]{
            if(Recording())
                Echo(QStringLiteral("click ") + path(), InModal(widget));
        });
    } else if(auto *slider = qobject_cast<QAbstractSlider *>(widget)){
        connect(slider, &QAbstractSlider::sliderReleased, this, [=]{
            if(Recording())
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + QString::number(slider->value()), InModal(widget));
        });
        // ponytail: focus/hover heuristic for keyboard, wheel and page-step changes; a change a
        // handler makes to a slider that happens to be under the mouse is recorded too (harmless
        // on replay). Upgrade: QAbstractSlider::actionTriggered plus a queued read of the value.
        connect(slider, &QAbstractSlider::valueChanged, this, [=](int value){
            if(Recording() && !slider->isSliderDown() && (slider->hasFocus() || slider->underMouse()))
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + QString::number(value), InModal(widget));
        });
    } else if(auto *spin = qobject_cast<QSpinBox *>(widget)){
        connect(spin, &QSpinBox::valueChanged, this, [=](int value){
            if(Recording() && (spin->hasFocus() || spin->underMouse()))
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + QString::number(value), InModal(widget));
        });
    } else if(auto *spin = qobject_cast<QDoubleSpinBox *>(widget)){
        connect(spin, &QDoubleSpinBox::valueChanged, this, [=](double value){
            if(Recording() && (spin->hasFocus() || spin->underMouse()))
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + QString::number(value), InModal(widget));
        });
    } else if(auto *combo = qobject_cast<QComboBox *>(widget)){
        connect(combo, &QComboBox::activated, this, [=](int index){
            if(Recording())
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + QString::number(index), InModal(widget));
        });
    } else if(auto *edit = qobject_cast<QLineEdit *>(widget)){
        connect(edit, &QLineEdit::editingFinished, this, [=]{
            if(Recording())
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + Quote(edit->text()), InModal(widget));
        });
    } else if(auto *keys = qobject_cast<QKeySequenceEdit *>(widget)){
        connect(keys, &QKeySequenceEdit::editingFinished, this, [=]{
            if(Recording())
                Echo(QStringLiteral("set ") + path() + QLatin1Char(' ') + Quote(ValueOf(keys)), InModal(widget));
        });
    } else if(auto *items = qobject_cast<QAbstractItemView *>(widget)){
        const auto row_line = [=](const char *command, const QModelIndex &index){
            QString line = QLatin1String(command) + QLatin1Char(' ') + path() + QLatin1Char(' ') + QString::number(index.row());
            const QString modifiers = ModifiersText(QGuiApplication::keyboardModifiers());
            return modifiers.isEmpty() ? line : line + QLatin1Char(' ') + modifiers;
        };
        connect(items, &QAbstractItemView::clicked, this, [=](const QModelIndex &index){
            if(Recording())
                Echo(row_line("select", index), InModal(widget));
        });
        connect(items, &QAbstractItemView::doubleClicked, this, [=](const QModelIndex &index){
            if(Recording())
                Echo(row_line("dblclick", index), InModal(widget));
        });
    } else if(auto *bar = qobject_cast<QTabBar *>(widget)){
        connect(bar, &QTabBar::tabBarClicked, this, [=](int index){
            if(!Recording() || index < 0)
                return;
            QWidget *owner = qobject_cast<QTabWidget *>(bar->parentWidget()) ? bar->parentWidget() : bar;
            Echo(QStringLiteral("set ") + Quote(PathOf(owner)) + QLatin1Char(' ') + QString::number(index), InModal(widget));
        });
    } else if(auto *group = qobject_cast<QGroupBox *>(widget)){
        // a checkable group box's title check box (the layer options sections)
        connect(group, &QGroupBox::clicked, this, [=](bool checked){
            if(Recording())
                Echo(QStringLiteral("set ") + path() + (checked ? QStringLiteral(" on") : QStringLiteral(" off")), InModal(widget));
        });
    }
    // emitted only for Qt::CustomContextMenu widgets (the layer list's "Layer options...")
    connect(widget, &QWidget::customContextMenuRequested, this, [=](const QPoint &pos){
        if(!Recording())
            return;
        QString line = QStringLiteral("rclick ") + path();
        if(auto *items = qobject_cast<QAbstractItemView *>(widget)){
            const QModelIndex index = items->indexAt(pos);
            if(index.isValid())
                line += QLatin1Char(' ') + QString::number(index.row());
        }
        Echo(line, InModal(widget));
    });
}

/// @details Records a triggered action (menu entry, shortcut) as `click`, once per action.
void ControlServer::HookAction(QAction *action)
{
    if(action->property("samctl_hooked").toBool() || action->isSeparator())
        return;
    action->setProperty("samctl_hooked", true);
    connect(action, &QAction::triggered, this, [this, action]{
        if(Recording())
            Echo(QStringLiteral("click ") + Quote(PathOf(action)), InContextMenu(action));
    });
}

/// @details A standard dialog's outcome as the one `dialog` line that reproduces it.
void ControlServer::RecordDialog(QWidget *dialog, int result)
{
    if(!Recording())
        return;
    QString line;
    if(auto *box = qobject_cast<QMessageBox *>(dialog)){
        QAbstractButton *clicked = box->clickedButton();
        if(!clicked){
            line = QStringLiteral("dialog reject");
        } else {
            const int standard = box->standardButton(clicked);
            const char *key = standard ? StandardButtonEnum().valueToKey(standard) : nullptr;
            line = QStringLiteral("dialog button ") + Quote(key ? QString::fromLatin1(key) : StripMnemonic(clicked->text()));
        }
    } else if(result != QDialog::Accepted){
        line = QStringLiteral("dialog reject");
    } else if(auto *files = qobject_cast<QFileDialog *>(dialog)){
        const QStringList chosen = files->selectedFiles();
        if(chosen.size() == 1){
            line = QStringLiteral("dialog file ") + Quote(chosen[0]) + QLatin1Char(' ') + Quote(files->selectedNameFilter());
        } else {
            line = QStringLiteral("dialog files");
            for(const QString &path : chosen)
                line += QLatin1Char(' ') + Quote(path);
        }
    } else if(auto *input = qobject_cast<QInputDialog *>(dialog)){
        if(input->inputMode() == QInputDialog::IntInput)
            line = QStringLiteral("dialog int ") + QString::number(input->intValue());
        else if(input->inputMode() == QInputDialog::DoubleInput)
            line = QStringLiteral("dialog double ") + QString::number(input->doubleValue());
        else
            line = QStringLiteral("dialog text ") + Quote(EncodeText(input->textValue()));
    } else if(auto *colors = qobject_cast<QColorDialog *>(dialog)){
        line = QStringLiteral("dialog color ") + colors->selectedColor().name(QColor::HexArgb);
    }
    if(!line.isEmpty())
        Echo(line, true);
}

/// @details True when a recorded line has a reader and does not come from a client command.
bool ControlServer::Recording() const
{
    return executing == 0
        && (!clients.isEmpty() || isSignalConnected(QMetaMethod::fromSignal(&ControlServer::Echoed)));
}

/**
 * @details Sends a recorded line to every client. Order matters for replay, and Qt calls this
 * recorder's slots AFTER the handlers Designer connected first: the handler of a click that
 * opens a dialog runs (and the dialog closes) before the click is reported. So lines that
 * answer something still being shown (`defer`: a modal's widgets and result, a context-menu
 * entry), or arrive while a modal or popup is open, wait in `deferred` and go out right after
 * the next undeferred line (the opener), or from an idle timer when no opener follows (a
 * dialog opened by a canvas click, which the event filter reported before the click ran).
 */
void ControlServer::Echo(const QString &line, bool defer)
{
    if(defer || QApplication::activeModalWidget() || QApplication::activePopupWidget()){
        deferred << line;
        if(!flush_scheduled){
            flush_scheduled = true;
            QTimer::singleShot(0, this, [this]{
                flush_scheduled = false;
                if(!QApplication::activeModalWidget() && !QApplication::activePopupWidget())
                    FlushDeferred();
            });
        }
        return;
    }
    deferred.prepend(line);
    FlushDeferred();
}

/// @details Emits and broadcasts the pending recorded lines in order.
void ControlServer::FlushDeferred()
{
    const QStringList lines = deferred;
    deferred.clear();
    for(const QString &line : lines){
        emit Echoed(line);
        const QByteArray data = QStringLiteral("event ").toUtf8() + line.toUtf8() + '\n';
        for(const QPointer<QLocalSocket> &client : clients){
            if(client){
                client->write(data);
                client->flush();
            }
        }
    }
}

/// @details A notice (`modal`, `info`, `closed`) for the client whose command is running.
void ControlServer::Notify(const QString &line)
{
    if(current_client){
        current_client->write(line.toUtf8() + '\n');
        current_client->flush();
    }
}

/**
 * @details Runs the received lines in order. Not from inside readyRead: Qt does not emit
 * readyRead again while its slot runs, and a command blocked in a dialog's exec() must still
 * receive the `dialog ...` that closes it. Here, a nested ProcessPending (queued from the
 * dialog's own event loop) runs it. Replies therefore come back last-in first-out around a
 * `modal` notice; samctl relies on that.
 */
void ControlServer::ProcessPending()
{
    while(!pending.isEmpty()){
        const auto [socket, line] = pending.takeFirst();
        if(!socket || line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QPointer<QLocalSocket> previous = current_client;
        current_client = socket;
        const QString reply = Execute(line);
        current_client = previous;
        if(socket){
            socket->write(reply.toUtf8() + '\n');
            socket->flush();
        }
    }
}

/// @details Accepts clients; each line they send is queued for ProcessPending().
void ControlServer::OnNewConnection()
{
    while(QLocalSocket *socket = server->nextPendingConnection()){
        clients << socket;
        ever_connected = true;
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]{
            while(socket->canReadLine())
                pending.append({socket, QString::fromUtf8(socket->readLine()).trimmed()});
            QMetaObject::invokeMethod(this, &ControlServer::ProcessPending, Qt::QueuedConnection);
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket]{ OnDisconnected(socket); });
    }
    UpdateNativeDialogs();
}

/**
 * @details Forgets the client. A headless SAM with no client left quits, but only once an
 * export has finished: destroying a running render thread would crash, and a script that
 * ends right after starting an export still expects the file. exit(), not quit(): Qt 6 quit()
 * closes the windows first, and MyMainWindow's unsaved-changes prompt would wait for nobody.
 */
void ControlServer::OnDisconnected(QLocalSocket *socket)
{
    clients.removeAll(socket);
    clients.removeAll(nullptr);
    socket->deleteLater();
    UpdateNativeDialogs();
    if(!headless || !clients.isEmpty())
        return;
    auto *poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, [this, poll]{
        if(!clients.isEmpty()){
            poll->deleteLater();
        } else if(!Busy()){
            poll->deleteLater();
            QCoreApplication::exit(0);
        }
    });
    poll->start(100);
}

/**
 * @details Native file dialogs (Windows shell, Linux portals) have no Qt widgets a command
 * could fill or the recorder could read: Qt's own are used while a client is attached.
 * The attribute is read when a dialog is created, so toggling it here is safe.
 */
void ControlServer::UpdateNativeDialogs()
{
    clients.removeAll(nullptr);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, headless || !clients.isEmpty());
}

/**
 * @details The recorder (canvas input, shortcuts) and the dialog watcher. A modal dialog
 * shown during a client command gets the queued `answer` if there is one; a message box in a
 * headless SAM is reported as `info` and closed with its escape (else default) button, so an
 * informational warning never hangs a script; anything else is reported as `modal` (and
 * `closed` when it goes away), telling the client its command waits for a `dialog` command.
 */
bool ControlServer::eventFilter(QObject *watched, QEvent *event)
{
    switch(event->type()){
    case QEvent::Show:
        if(watched->isWidgetType())
            WidgetShown(static_cast<QWidget *>(watched));
        break;
    case QEvent::Hide:
        if(announced.contains(watched)){
            const QPointer<QLocalSocket> client = announced.take(watched);
            if(client){
                client->write("closed\n");
                client->flush();
            }
        }
        break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove: {
        if(watched != view->viewport() || !Recording())
            break;
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if(event->type() == QEvent::MouseMove && mouse->buttons() == Qt::NoButton)
            break; // ponytail: hover is not recorded (only previews follow it)
        if(event->type() == QEvent::MouseButtonRelease && skip_release){
            skip_release = false; // the release of a double-click is part of `mouse dblclick`
            break;
        }
        static const QHash<int, QString> kinds = {
            {QEvent::MouseButtonPress, QStringLiteral("press")},
            {QEvent::MouseButtonRelease, QStringLiteral("release")},
            {QEvent::MouseButtonDblClick, QStringLiteral("dblclick")},
            {QEvent::MouseMove, QStringLiteral("move")},
        };
        const QPointF scene = view->mapToScene(mouse->position().toPoint());
        QString line = QStringLiteral("mouse ") + kinds[event->type()] + QLatin1Char(' ')
                     + Num(scene.x()) + QLatin1Char(' ') + Num(scene.y());
        if(event->type() != QEvent::MouseMove)
            line += QLatin1Char(' ') + ButtonText(mouse->button());
        const QString modifiers = ModifiersText(mouse->modifiers());
        if(!modifiers.isEmpty())
            line += QLatin1Char(' ') + modifiers;
        skip_release = event->type() == QEvent::MouseButtonDblClick;
        Echo(line);
        break;
    }
    case QEvent::Wheel: {
        if(watched != view->viewport() || !Recording())
            break;
        const auto *wheel = static_cast<QWheelEvent *>(event);
        const QPointF scene = view->mapToScene(wheel->position().toPoint());
        QString line = QStringLiteral("wheel ") + Num(scene.x()) + QLatin1Char(' ') + Num(scene.y())
                     + QLatin1Char(' ') + QString::number(wheel->angleDelta().y());
        const QString modifiers = ModifiersText(wheel->modifiers());
        if(!modifiers.isEmpty())
            line += QLatin1Char(' ') + modifiers;
        Echo(line);
        break;
    }
    case QEvent::KeyPress: {
        if(watched != view || !Recording())
            break;
        const auto *key = static_cast<QKeyEvent *>(event);
        static const QList<int> modifier_keys = {Qt::Key_Shift, Qt::Key_Control, Qt::Key_Alt,
                                                 Qt::Key_Meta, Qt::Key_AltGr, Qt::Key_CapsLock};
        if(modifier_keys.contains(key->key()) || key->key() == 0 || key->key() == Qt::Key_unknown)
            break;
        const QKeyCombination combination(key->modifiers() & ~Qt::KeypadModifier, Qt::Key(key->key()));
        Echo(QStringLiteral("key ") + Quote(QKeySequence(combination).toString(QKeySequence::PortableText)));
        break;
    }
    case QEvent::Shortcut:
        // QShortcut (the canvas undo/redo): it eats the key before any widget sees it
        if(qobject_cast<QShortcut *>(watched) && Recording())
            Echo(QStringLiteral("key ")
                 + Quote(static_cast<QShortcutEvent *>(event)->key().toString(QKeySequence::PortableText)));
        break;
    default:
        break;
    }
    return false;
}

/// @details See eventFilter(): hooks a widget being shown, and watches dialogs and popups.
void ControlServer::WidgetShown(QWidget *widget)
{
    Hook(widget);
    for(QAction *action : widget->actions())
        HookAction(action);
    if(!widget->isWindow())
        return;
    auto *menu = qobject_cast<QMenu *>(widget);
    auto *dialog = qobject_cast<QDialog *>(widget);
    const bool popup = menu && widget->windowType() == Qt::Popup;
    if(!popup && !(dialog && dialog->isModal()))
        return;
    auto *box = qobject_cast<QMessageBox *>(widget);
    if(dialog && executing > 0 && !answers.isEmpty()){
        const QStringList answer = answers.takeFirst();
        const QPointer<QDialog> target = dialog;
        // applied once exec() runs its loop: closing it from inside show() would be too early
        QTimer::singleShot(0, this, [this, target, answer]{
            if(!target)
                return;
            const QString error = ApplyDialog(target, answer);
            if(!error.isEmpty()){
                answer_error = error;
                target->reject();
            }
        });
        return;
    }
    if(box && headless){
        Notify(QStringLiteral("info ") + Quote(OneLine(box->windowTitle() + QStringLiteral(": ") + box->text())));
        const QPointer<QMessageBox> target = box;
        QTimer::singleShot(0, this, [target]{
            if(!target)
                return;
            QAbstractButton *button = target->escapeButton();
            if(!button)
                button = target->defaultButton();
            if(button)
                button->click();
            else
                target->reject();
        });
        return;
    }
    if(executing == 0 || !current_client)
        return;
    QString line = QStringLiteral("modal ") + QLatin1String(widget->metaObject()->className())
                 + QLatin1Char(' ') + Quote(OneLine(widget->windowTitle()));
    if(box)
        line += QLatin1Char(' ') + Quote(OneLine(box->text()));
    if(popup){
        QStringList entries;
        for(QAction *action : menu->actions())
            if(action->isVisible() && !action->isSeparator())
                entries << StripMnemonic(action->text());
        line += QLatin1Char(' ') + Quote(entries.join(QStringLiteral(" | ")));
    }
    Notify(line);
    announced.insert(widget, current_client);
}
