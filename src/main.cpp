#include "board.h"
#include "instance.h"
#include "video.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <cstdio>

int main(int argc, char **argv)
{
    bool platformOverride = qEnvironmentVariableIsSet("QT_QPA_PLATFORM");
    bool removeRequested = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray argument(argv[i]);
        removeRequested |= argument == "--remove";
        platformOverride |= argument == "-platform" || argument == "--platform"
            || argument.startsWith("-platform=") || argument.startsWith("--platform=");
    }
    if (!platformOverride)
        qputenv("QT_QPA_PLATFORM", removeRequested ? "offscreen" : "wayland");
    if (!qEnvironmentVariableIsSet("QT_QUICK_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName("qml-media-pinboard");
    QGuiApplication::setApplicationDisplayName("Media Pinboard");

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"app-id", "Set the Wayland application ID.", "id", "qml-media-pinboard"});
    parser.addOption({"text-editor", "Set the text editor command. Use %f for the file path.", "cmd"});
    parser.addOption({"remove", "Remove matching cards from the board without activating the window."});
    parser.addPositionalArgument("files", "Files to add to the board, or to remove with --remove.", "[files...]");
    parser.process(app);
    const QString appId = parser.value("app-id");
    if (appId.trimmed().isEmpty())
        parser.showHelp(1);
    QGuiApplication::setDesktopFileName(appId);

    QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
    if (!QDir::isAbsolutePath(stateHome))
        stateHome = QDir::homePath() + "/.local/state";
    const QString stateDir = QDir(stateHome).filePath("qml-media-pinboard");
    QStringList files;
    for (const auto &argument : parser.positionalArguments())
        files.append(QFileInfo(argument).absoluteFilePath());

    const auto command = parser.isSet("remove") ? InstanceCommand::Remove : InstanceCommand::Activate;
    if (command == InstanceCommand::Remove && files.isEmpty())
        return 0;
    auto claim = SingleInstance::claim(stateDir, files, command);
    if (std::holds_alternative<Forwarded>(claim))
        return 0;
    if (const auto *error = std::get_if<StartupError>(&claim)) {
        std::fprintf(stderr, "%s\n", qUtf8Printable(error->message));
        return 1;
    }
    auto &instance = std::get<std::unique_ptr<SingleInstance>>(claim);

    const QString textEditor = parser.isSet("text-editor") ? parser.value("text-editor")
        : qEnvironmentVariable("QML_MEDIA_PINBOARD_TEXT_EDITOR");
    auto opened = Board::open(stateDir, textEditor);
    if (const auto *error = std::get_if<StartupError>(&opened)) {
        std::fprintf(stderr, "%s\n", qUtf8Printable(error->message));
        return 1;
    }
    auto &board = std::get<std::unique_ptr<Board>>(opened);
    if (command == InstanceCommand::Remove) {
        board->removePaths(files);
        return 0;
    }
    registerMediaItems();
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"board", QVariant::fromValue(board.get())}});
    engine.load(QUrl("qrc:/src/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return 1;
    QObject::connect(instance.get(), &SingleInstance::activated, window,
                     [window, &board](const QStringList &paths) { activateBoard(*window, *board, paths); });
    QObject::connect(instance.get(), &SingleInstance::removeRequested, board.get(), &Board::removePaths);
    if (!files.isEmpty())
        activateBoard(*window, *board, files);
    return app.exec();
}
