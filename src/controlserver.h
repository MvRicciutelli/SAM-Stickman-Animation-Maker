#ifndef CONTROLSERVER_H
#define CONTROLSERVER_H

#include <QObject>
#include <QHash>
#include <QPointer>
#include <QStringList>

class QAction;
class QLocalServer;
class QLocalSocket;
class QWidget;
class MyView;

/**
 * @brief Command-line control of a running SAM: a line protocol over QLocalServer (named pipe
 *        on Windows, Unix socket on Linux) that drives the UI by name, plus a recorder that
 *        echoes the user's own GUI actions back in the same syntax.
 *
 * Commands act on widgets, QActions, the canvas and modal dialogs exactly as a user would
 * (QAbstractButton::click(), synthetic mouse/key input through the window system), so every
 * Designer handler runs unchanged: no per-feature code. The client is `samctl`
 * (tools/samctl); the protocol and the command list are in docs/ARCH_CLI.md.
 */
class ControlServer : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Hooks the recorder onto the application.
     * @param window the main window (searched for targets, parent of the menu QActions).
     * @param view the canvas: `mouse`/`wheel`/`key` coordinates are its scene coordinates.
     * @param headless true for `SAM --headless`: message boxes nobody answered are closed,
     *        and the process quits when its last client leaves.
     * @param parent QObject parent.
     */
    ControlServer(QWidget *window, MyView *view, bool headless, QObject *parent = nullptr);
    ~ControlServer();

    /**
     * @brief The per-user server name a GUI listens on and `samctl` attaches to.
     * @return "sam-control-<user name>".
     */
    static QString DefaultName();

    /**
     * @brief Starts listening; refuses a name another live SAM already serves.
     * @param name server name (DefaultName() or the `--server` argument).
     * @return true when listening.
     */
    bool Listen(const QString &name);

    /**
     * @brief Runs one command line (the socket handler and the tests both go through it).
     * @param line a command, tokenized like a shell line (double quotes group).
     * @return "ok [payload]" or "err <message>".
     */
    QString Execute(const QString &line);

    /**
     * @brief Quotes a token so QProcess::splitCommand() reads it back unchanged.
     * @param token the raw token.
     * @return the token, quoted only when it is empty or holds a space or a quote.
     */
    static QString Quote(const QString &token);

signals:
    /**
     * @brief A GUI action the user performed, as the command that replays it.
     * @param line the command line (also sent to every client as "event <line>").
     */
    void Echoed(const QString &line);

protected:
    /**
     * @brief Recorder and dialog watcher: canvas input, shortcuts, widgets being shown,
     *        modal dialogs and popup menus opening and closing.
     */
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /// @brief Dispatches a tokenized command (aliases included). @return "ok ..."/"err ...".
    QString Run(const QStringList &args);
    /// @brief Runs alias steps in order; a click that leaves a queued answer unused fails.
    QString Macro(const QList<QStringList> &commands);
    /// @brief Finds a widget/action by address. @param error set when nothing or several match.
    QObject *Resolve(const QString &target, QString *error) const;
    /// @brief The shortest address Resolve() maps back to @p object.
    QString PathOf(QObject *object) const;
    /// @brief `click <target>`: button click, action trigger, or a real click on a widget.
    QString Click(const QString &target);
    /// @brief `set <target> <value>`: value of a slider, spin box, combo, line edit, tab, toggle.
    QString Set(const QString &target, const QString &value);
    /// @brief `get <target>`: the value Set() takes.
    QString Get(const QString &target);
    /// @brief `select`/`dblclick`/`rclick`: a real click on a list row or widget.
    QString ItemClick(const QStringList &args, bool double_click, bool right);
    /// @brief `mouse ...`: canvas input in scene coordinates.
    QString Mouse(const QStringList &args);
    /// @brief `wheel <x> <y> <delta> [mods]` on the canvas.
    QString Wheel(const QStringList &args);
    /// @brief `grab <file.png> [target] [x y w h]`: saves the canvas or a widget, or a rectangle of it.
    QString Grab(const QStringList &args);
    /// @brief `key <sequence> [target]` through the window system (shortcuts fire).
    QString Key(const QStringList &args);
    /// @brief Fills/closes an open dialog. @return an error message, empty on success.
    QString ApplyDialog(QWidget *dialog, const QStringList &sub);
    /// @brief `list [widgets|all|actions|dialog]` as JSON.
    QString List(const QString &scope);
    /// @brief The document summary `state` returns, as JSON.
    QString State() const;
    /// @brief `wait`: returns once no export is running.
    QString Wait();
    /// @brief True while an image export thread or an encoder process runs.
    bool Busy() const;
    /// @brief Injects one mouse event at @p local in @p widget through its window.
    /// @param type a QEvent::Type (press, release or move). @return false with @p error set.
    bool SendMouse(QWidget *widget, const QPointF &local, int type, Qt::MouseButton button,
                   Qt::KeyboardModifiers modifiers, bool double_click, QString *error);
    /// @brief Connects the recorder to one widget's user-only signals (once).
    void Hook(QWidget *widget);
    /// @brief Connects the recorder to one action's triggered signal (once).
    void HookAction(QAction *action);
    /// @brief Show event: hooks the widget; applies answers to / announces modals and popups.
    void WidgetShown(QWidget *widget);
    /// @brief Records the outcome of a standard Qt dialog as one `dialog` line.
    void RecordDialog(QWidget *dialog, int result);
    /// @brief True when a recorded line has a reader and no client command is running.
    bool Recording() const;
    /// @brief Broadcasts a recorded line, keeping openers before what they opened.
    /// @param defer true for a line that answers something still on screen.
    void Echo(const QString &line, bool defer = false);
    /// @brief Broadcasts the deferred recorded lines.
    void FlushDeferred();
    /// @brief Sends a notice line to the client of the running command.
    void Notify(const QString &line);
    /// @brief Runs queued client lines (outside readyRead, see the source).
    void ProcessPending();
    /// @brief Accepts new clients.
    void OnNewConnection();
    /// @brief Drops a client; a headless SAM quits when the last one leaves.
    void OnDisconnected(QLocalSocket *socket);
    /// @brief Qt's own dialogs while a client is attached (native ones cannot be driven).
    void UpdateNativeDialogs();

    QWidget *window;
    MyView *view;
    bool headless;
    QLocalServer *server = nullptr;
    QList<QPointer<QLocalSocket>> clients;
    QList<QPair<QPointer<QLocalSocket>, QString>> pending; ///< received lines not yet run
    QPointer<QLocalSocket> current_client; ///< client of the command in flight
    int executing = 0;           ///< >0 while a client command runs: suppresses the echo
    QList<QStringList> answers;  ///< queued `answer` dialog sub-commands, applied on show
    QString answer_error;        ///< why the last queued answer could not be applied
    QStringList deferred;        ///< echo lines waiting for the action that opened them
    bool flush_scheduled = false;
    QHash<QObject *, QPointer<QLocalSocket>> announced; ///< modals reported by a `modal` notice
    QString base_dir;            ///< client's working directory (`cwd`), for relative paths
    Qt::MouseButtons synthetic_buttons;
    int synthetic_time = 0;      ///< timestamps of synthetic mouse input (double-click detection)
    bool skip_release = false;   ///< recorder: the release ending a double-click is not a line
    bool ever_connected = false;
};

#endif // CONTROLSERVER_H
