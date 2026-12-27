#pragma once

#include "board.h"

#include <QLocalServer>
#include <QLockFile>

class QWindow;

enum class InstanceCommand { Activate, Remove };

struct Forwarded {};

class SingleInstance final : public QObject {
    Q_OBJECT

public:
    static std::variant<std::unique_ptr<SingleInstance>, Forwarded, StartupError>
        claim(const QString &directory, const QStringList &files,
              InstanceCommand command = InstanceCommand::Activate);

signals:
    void activated(const QStringList &files);
    void removeRequested(const QStringList &files);

private:
    explicit SingleInstance(const QString &directory);
    void acceptConnections();

    QLockFile lock_;
    QLocalServer server_;
};

QString instanceServerName(const QString &directory);
void activateBoard(QWindow &window, Board &board, const QStringList &files);
