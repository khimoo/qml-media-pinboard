#include "board.h"
#include "video.h"

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>

int main(int argc, char **argv)
{
    bool platformOverride = qEnvironmentVariableIsSet("QT_QPA_PLATFORM");
    for (int i = 1; i < argc; ++i) {
        const QByteArray argument(argv[i]);
        platformOverride |= argument == "-platform" || argument == "--platform"
            || argument.startsWith("-platform=") || argument.startsWith("--platform=");
    }
    if (!platformOverride)
        qputenv("QT_QPA_PLATFORM", "wayland");
    if (!qEnvironmentVariableIsSet("QT_QUICK_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName("qml-media-pinboard");
    QGuiApplication::setApplicationDisplayName("Media Pinboard");

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"app-id", "Set the Wayland application ID.", "id", "qml-media-pinboard"});
    parser.addOption({"text-editor", "Set the text editor command. Use %f for the file path.", "cmd"});
    parser.process(app);
    const QString appId = parser.value("app-id");
    if (appId.trimmed().isEmpty())
        parser.showHelp(1);
    QGuiApplication::setDesktopFileName(appId);

    QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
    if (!QDir::isAbsolutePath(stateHome))
        stateHome = QDir::homePath() + "/.local/state";
    const QString textEditor = parser.isSet("text-editor") ? parser.value("text-editor")
        : qEnvironmentVariable("QML_MEDIA_PINBOARD_TEXT_EDITOR");
    Board board(QDir(stateHome).filePath("qml-media-pinboard"), nullptr, textEditor);
    registerMediaItems();
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"board", QVariant::fromValue(&board)}});
    engine.load(QUrl("qrc:/src/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
