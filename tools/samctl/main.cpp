// samctl: drives SAM from a terminal, through the ControlServer every SAM runs
// (src/controlserver.h). Protocol and commands: docs/ARCH_CLI.md.
//
//   samctl [--attach|--headless] [--sam <path>] [--verbose] [-c <command>]... [script|-]
//
// Attaches to the SAM window of this user if one is open, otherwise starts `SAM --headless`
// (no window, no display needed) and drives that one. Commands come from -c, a script file,
// or stdin; with none of them and stdin a terminal, it is an interactive session that also
// prints the user's GUI actions as commands (record with `samctl --attach > session.txt`).

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QTextStream>
#include <QThread>

#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#ifdef Q_OS_WIN
#include <io.h>
#include <stdio.h>
static bool StdinIsTerminal() { return _isatty(_fileno(stdin)) != 0; }
#else
#include <unistd.h>
static bool StdinIsTerminal() { return isatty(fileno(stdin)) != 0; }
#endif

namespace {

enum ExitCode { EXIT_OK = 0, EXIT_COMMAND_FAILED = 1, EXIT_NO_SAM = 2, EXIT_CONNECTION_LOST = 3 };

QTextStream &Out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &Err()
{
    static QTextStream stream(stderr);
    return stream;
}

/// The name a SAM window listens on: same rule as ControlServer::DefaultName().
QString DefaultName()
{
    QString user = qEnvironmentVariable("USERNAME");
    if(user.isEmpty())
        user = qEnvironmentVariable("USER");
    user.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")));
    return QStringLiteral("sam-control-") + user;
}

/// The SAM executable shipped next to samctl (also inside the AppImage's usr/bin).
QString DefaultSamPath()
{
#ifdef Q_OS_WIN
    const QString name = QStringLiteral("SAM.exe");
#else
    const QString name = QStringLiteral("SAM");
#endif
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

enum ReadResult { READ_LINE, READ_TIMEOUT, READ_CLOSED };

/// One protocol line from SAM; timeout_ms -1 waits as long as it takes.
ReadResult ReadLine(QLocalSocket &socket, QString *line, int timeout_ms)
{
    while(!socket.canReadLine()){
        if(socket.state() != QLocalSocket::ConnectedState)
            return READ_CLOSED;
        if(!socket.waitForReadyRead(timeout_ms))
            return socket.state() == QLocalSocket::ConnectedState ? READ_TIMEOUT : READ_CLOSED;
    }
    *line = QString::fromUtf8(socket.readLine()).trimmed();
    return READ_LINE;
}

void Send(QLocalSocket &socket, const QString &command)
{
    socket.write(command.toUtf8() + '\n');
    socket.flush();
}

/**
 * Replies come back last-in first-out: a command that opens a dialog only answers after the
 * `dialog ...` command that closes it. `in_flight` is that stack; an entry is true while its
 * command waits on a dialog (`modal` notice, cleared by `closed`), which is when the next
 * line may be sent. Returns false on `err`.
 */
bool Handle(const QString &line, QList<bool> &in_flight)
{
    if(line == QLatin1String("ok") || line.startsWith(QLatin1String("ok "))){
        if(!in_flight.isEmpty())
            in_flight.removeLast();
        const QString payload = line.mid(3);
        if(!payload.isEmpty())
            Out() << payload << Qt::endl;
        return true;
    }
    if(line.startsWith(QLatin1String("err"))){
        if(!in_flight.isEmpty())
            in_flight.removeLast();
        Err() << "error: " << line.mid(4) << Qt::endl;
        return false;
    }
    if(line.startsWith(QLatin1String("event "))){
        Out() << line.mid(6) << Qt::endl; // a GUI action, as the command that replays it
        return true;
    }
    if(line.startsWith(QLatin1String("modal "))){
        if(!in_flight.isEmpty())
            in_flight.last() = true;
        Err() << "[" << line << "] answer it with a dialog command" << Qt::endl;
        return true;
    }
    if(line == QLatin1String("closed")){
        for(int i = in_flight.size() - 1; i >= 0; i--){
            if(in_flight[i]){
                in_flight[i] = false;
                break;
            }
        }
        return true;
    }
    Err() << "[" << line << "]" << Qt::endl; // info notices
    return true;
}

/// Runs commands one after the other, stopping at the first error.
int RunScript(QLocalSocket &socket, const std::function<bool(QString *)> &next_command)
{
    QList<bool> in_flight;
    QString command;
    QString line;
    while(next_command(&command)){
        command = command.trimmed();
        if(command.isEmpty() || command.startsWith(QLatin1Char('#')))
            continue;
        Send(socket, command);
        in_flight.append(false);
        while(!in_flight.isEmpty() && !in_flight.last()){
            if(ReadLine(socket, &line, -1) != READ_LINE){
                Err() << "error: SAM closed the connection" << Qt::endl;
                return EXIT_CONNECTION_LOST;
            }
            if(!Handle(line, in_flight))
                return EXIT_COMMAND_FAILED;
        }
    }
    while(!in_flight.isEmpty()){
        if(in_flight.last()){
            Err() << "error: the commands ended with a dialog still open (close it with `dialog ...`)" << Qt::endl;
            return EXIT_COMMAND_FAILED;
        }
        if(ReadLine(socket, &line, -1) != READ_LINE){
            Err() << "error: SAM closed the connection" << Qt::endl;
            return EXIT_CONNECTION_LOST;
        }
        if(!Handle(line, in_flight))
            return EXIT_COMMAND_FAILED;
    }
    return EXIT_OK;
}

/// Sends what the user types while printing whatever SAM says, GUI actions included.
int RunInteractive(QLocalSocket &socket)
{
    // std::getline blocks, and stdin cannot be polled portably (Windows): read it on a thread
    std::mutex mutex;
    std::deque<std::string> typed;
    bool end_of_input = false;
    std::thread([&mutex, &typed, &end_of_input]{
        std::string text;
        while(std::getline(std::cin, text)){
            std::lock_guard<std::mutex> lock(mutex);
            typed.push_back(text);
        }
        std::lock_guard<std::mutex> lock(mutex);
        end_of_input = true;
    }).detach();
    Err() << "connected; type commands (docs/ARCH_CLI.md), end with Ctrl+D (Ctrl+Z Enter on Windows)" << Qt::endl;
    QList<bool> in_flight;
    QString line;
    while(true){
        ReadResult result = ReadLine(socket, &line, 50);
        while(result == READ_LINE){
            Handle(line, in_flight);
            result = ReadLine(socket, &line, 0);
        }
        if(result == READ_CLOSED){
            Err() << "SAM closed the connection" << Qt::endl;
            return EXIT_OK;
        }
        std::lock_guard<std::mutex> lock(mutex);
        while(!typed.empty()){
            const QString command = QString::fromStdString(typed.front()).trimmed();
            typed.pop_front();
            if(!command.isEmpty() && !command.startsWith(QLatin1Char('#'))){
                Send(socket, command);
                in_flight.append(false);
            }
        }
        if(end_of_input)
            return EXIT_OK;
    }
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("samctl"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Drives SAM - Stickman Animation Maker from the command line.\n"
        "Attaches to your open SAM window if there is one, otherwise runs SAM headless.\n"
        "Commands: docs/ARCH_CLI.md, or `list` / `state` for what is there."));
    parser.addHelpOption();
    const QCommandLineOption attach(QStringLiteral("attach"), QStringLiteral("Only attach to an open SAM window; fail if there is none."));
    const QCommandLineOption headless(QStringLiteral("headless"), QStringLiteral("Always start a new headless SAM, even if a window is open."));
    const QCommandLineOption command(QStringLiteral("c"), QStringLiteral("Run <command> (repeatable, in order)."), QStringLiteral("command"));
    const QCommandLineOption sam_path(QStringLiteral("sam"), QStringLiteral("SAM executable to start (default: next to samctl)."), QStringLiteral("path"), DefaultSamPath());
    const QCommandLineOption verbose(QStringLiteral("verbose"), QStringLiteral("Show the headless SAM's own output."));
    parser.addOptions({attach, headless, command, sam_path, verbose});
    parser.addPositionalArgument(QStringLiteral("script"), QStringLiteral("File of commands, one per line (- for stdin)."), QStringLiteral("[script]"));
    parser.process(app);
    if(parser.isSet(attach) && parser.isSet(headless)){
        Err() << "error: --attach and --headless exclude each other" << Qt::endl;
        return EXIT_NO_SAM;
    }

    QLocalSocket socket;
    QProcess sam;
    bool connected = false;
    if(!parser.isSet(headless)){
        socket.connectToServer(DefaultName());
        connected = socket.waitForConnected(500);
    }
    if(!connected && parser.isSet(attach)){
        Err() << "error: no open SAM window to attach to" << Qt::endl;
        return EXIT_NO_SAM;
    }
    if(!connected){
        const QString server = QStringLiteral("sam-ctl-") + QString::number(QCoreApplication::applicationPid());
        sam.setProgram(parser.value(sam_path));
        sam.setArguments({QStringLiteral("--headless"), QStringLiteral("--server"), server});
        if(parser.isSet(verbose)){
            sam.setProcessChannelMode(QProcess::ForwardedChannels);
        } else {
            sam.setStandardOutputFile(QProcess::nullDevice());
            sam.setStandardErrorFile(QProcess::nullDevice());
        }
        sam.start();
        if(!sam.waitForStarted(10000)){
            Err() << "error: cannot start " << sam.program() << ": " << sam.errorString() << Qt::endl;
            return EXIT_NO_SAM;
        }
        // SAM loads its brushes and libraries before it listens
        for(int attempt = 0; attempt < 600 && !connected; attempt++){
            if(sam.state() == QProcess::NotRunning){
                Err() << "error: SAM exited during startup (try --verbose)" << Qt::endl;
                return EXIT_NO_SAM;
            }
            socket.abort();
            socket.connectToServer(server);
            connected = socket.waitForConnected(100);
            if(!connected)
                QThread::msleep(100);
        }
        if(!connected){
            Err() << "error: the headless SAM did not answer" << Qt::endl;
            return EXIT_NO_SAM;
        }
    }

    // relative paths in commands are the user's, not SAM's working directory
    QStringList commands = {QStringLiteral("cwd ") + QStringLiteral("\"") + QDir::currentPath() + QStringLiteral("\"")};
    commands += parser.values(command);
    const QStringList positional = parser.positionalArguments();
    QFile script;
    int code = EXIT_OK;
    if(parser.isSet(command) || !positional.isEmpty() || !StdinIsTerminal()){
        const QString script_path = positional.value(0, parser.isSet(command) ? QString() : QStringLiteral("-"));
        if(script_path == QLatin1String("-")){
            if(!script.open(stdin, QIODevice::ReadOnly | QIODevice::Text)){
                Err() << "error: cannot read stdin" << Qt::endl;
                return EXIT_COMMAND_FAILED;
            }
        } else if(!script_path.isEmpty()){
            script.setFileName(script_path);
            if(!script.open(QIODevice::ReadOnly | QIODevice::Text)){
                Err() << "error: cannot read " << script_path << ": " << script.errorString() << Qt::endl;
                return EXIT_COMMAND_FAILED;
            }
        }
        int next = 0;
        code = RunScript(socket, [&](QString *line){
            if(next < commands.size()){
                *line = commands[next++];
                return true;
            }
            if(!script.isOpen())
                return false;
            const QByteArray data = script.readLine(); // blocks on a pipe; empty only at the end
            *line = QString::fromUtf8(data);
            return !data.isEmpty();
        });
    } else {
        code = RunScript(socket, [&](QString *line){
            if(commands.isEmpty())
                return false;
            *line = commands.takeFirst();
            return true;
        });
        if(code == EXIT_OK)
            code = RunInteractive(socket);
    }
    socket.disconnectFromServer();
    // a headless SAM quits on its own once its exports are done (ControlServer::OnDisconnected)
    if(sam.state() != QProcess::NotRunning)
        sam.waitForFinished(-1);
    return code;
}
