#include "instance.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QThread>
#include <QWindow>
#include <algorithm>

namespace {
constexpr qsizetype maxMessageSize = 1024 * 1024;
constexpr int retryInterval = 50;
}

QString instanceServerName(const QString &directory)
{
    const QDir stateDir(directory);
    const QString canonical = stateDir.canonicalPath();
    const auto hash = QCryptographicHash::hash(
        (canonical.isEmpty() ? stateDir.absolutePath() : canonical).toUtf8(), QCryptographicHash::Sha256);
    const QString fileName = "qml-media-pinboard-" + QString::fromLatin1(hash.toHex().first(32)) + ".sock";
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (QDir::isAbsolutePath(runtime) && QDir(runtime).exists()) {
        const QString name = QDir(runtime).filePath(fileName);
        if (name.toUtf8().size() <= 107)
            return name;
    }
    return QDir(QDir::tempPath()).filePath(fileName);
}

SingleInstance::SingleInstance(const QString &directory)
    : lock_(QDir(directory).filePath("board.lock"))
{
    lock_.setStaleLockTime(0);
    connect(&server_, &QLocalServer::newConnection, this, &SingleInstance::acceptConnections);
}

std::variant<std::unique_ptr<SingleInstance>, Forwarded, StartupError>
SingleInstance::claim(const QString &directory, const QStringList &files, InstanceCommand command)
{
    if (!QDir().mkpath(directory))
        return StartupError{tr("Cannot create the state directory: %1").arg(directory)};

    auto instance = std::unique_ptr<SingleInstance>(new SingleInstance(directory));
    const QString name = instanceServerName(directory);
    const QDeadlineTimer deadline(3000);
    while (!deadline.hasExpired()) {
        if (instance->lock_.tryLock(0)) {
            if (command == InstanceCommand::Remove)
                return instance;
            QLocalServer::removeServer(name);
            instance->server_.setSocketOptions(QLocalServer::UserAccessOption);
            if (!instance->server_.listen(name))
                return StartupError{tr("Cannot listen on %1: %2").arg(name, instance->server_.errorString())};
            return instance;
        }
        if (instance->lock_.error() != QLockFile::LockFailedError)
            return StartupError{tr("Cannot lock the state directory: %1").arg(directory)};

        QLocalSocket socket;
        socket.connectToServer(name, QIODevice::WriteOnly);
        if (socket.state() != QLocalSocket::ConnectedState
            && !socket.waitForConnected(static_cast<int>(std::min<qint64>(retryInterval, deadline.remainingTime())))) {
            QThread::msleep(static_cast<unsigned long>(std::min<qint64>(retryInterval, deadline.remainingTime())));
            continue;
        }

        const QJsonObject message{{"command", command == InstanceCommand::Remove ? "remove" : "activate"},
                                  {"files", QJsonArray::fromStringList(files)}};
        const QByteArray payload = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
        if (payload.size() - 1 > maxMessageSize)
            return StartupError{tr("The file list is too large to forward.")};
        if (socket.write(payload) != payload.size())
            return StartupError{tr("Cannot forward files: %1").arg(socket.errorString())};
        while (socket.bytesToWrite() > 0) {
            if (!socket.waitForBytesWritten(static_cast<int>(deadline.remainingTime())))
                return StartupError{tr("Cannot forward files: %1").arg(socket.errorString())};
        }
        socket.disconnectFromServer();
        if (socket.state() != QLocalSocket::UnconnectedState
            && !socket.waitForDisconnected(static_cast<int>(deadline.remainingTime())))
            return StartupError{tr("Cannot finish forwarding files: %1").arg(socket.errorString())};
        return Forwarded{};
    }
    return StartupError{tr("Timed out contacting the running instance for %1.").arg(directory)};
}

void SingleInstance::acceptConnections()
{
    while (auto *socket = server_.nextPendingConnection()) {
        socket->setReadBufferSize(maxMessageSize + 2);
        const auto read = [this, socket, buffer = std::make_shared<QByteArray>()] {
            while (socket->bytesAvailable() > 0) {
                *buffer += socket->readLine(maxMessageSize + 2 - buffer->size());
                const bool complete = buffer->endsWith('\n');
                if (buffer->size() - (complete ? 1 : 0) > maxMessageSize) {
                    socket->disconnect(this);
                    socket->abort();
                    socket->deleteLater();
                    return;
                }
                if (!complete)
                    return;

                const auto message = QJsonDocument::fromJson(*buffer).object();
                buffer->clear();
                const auto files = message.value("files");
                const auto command = message.value("command").toString();
                if ((command != "activate" && command != "remove") || !files.isArray())
                    continue;

                const auto entries = files.toArray();
                if (std::all_of(entries.cbegin(), entries.cend(), [](const QJsonValue &entry) {
                    return entry.isString();
                })) {
                    QStringList paths;
                    for (const auto &entry : entries)
                        paths.append(entry.toString());
                    if (command == "remove")
                        emit removeRequested(paths);
                    else
                        emit activated(paths);
                }
            }
        };
        connect(socket, &QLocalSocket::readyRead, this, read);
        connect(socket, &QLocalSocket::disconnected, this, [socket, read] {
            read();
            socket->deleteLater();
        });
        read();
        if (socket->state() == QLocalSocket::UnconnectedState)
            socket->deleteLater();
    }
}

void activateBoard(QWindow &window, Board &board, const QStringList &files)
{
    window.show();
    window.raise();
    window.requestActivate();
    if (files.isEmpty())
        return;

    QList<QUrl> urls;
    for (const auto &file : files)
        urls.append(QUrl::fromLocalFile(file));
    board.importFiles(urls, QPointF(window.width() / 2.0, window.height() / 2.0));
}
