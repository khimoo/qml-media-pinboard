#include "board.h"
#include "instance.h"
#include "video.h"

#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QMimeData>
#include <QProcess>
#include <QSaveFile>
#include <QSignalSpy>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>


namespace {
bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

std::unique_ptr<Board> openBoard(const QString &directory)
{
    auto result = Board::open(directory);
    if (auto *board = std::get_if<std::unique_ptr<Board>>(&result))
        return std::move(*board);
    return nullptr;
}

QString appStateDirectory()
{
    return QDir(qEnvironmentVariable("XDG_STATE_HOME")).filePath("qml-media-pinboard");
}

QStringList savedPaths(const QString &state)
{
    const auto board = QJsonDocument::fromJson(readFile(QDir(state).filePath("board.json"))).object();
    QStringList paths;
    for (const auto &card : board.value("cards").toArray())
        paths.append(card.toObject().value("path").toString());
    return paths;
}

bool canConnect(const QString &state)
{
    QLocalSocket socket;
    socket.connectToServer(instanceServerName(state));
    return socket.state() == QLocalSocket::ConnectedState || socket.waitForConnected(50);
}

void loadUI(QQmlApplicationEngine &engine, Board &board)
{
    engine.setInitialProperties({{"board", QVariant::fromValue(&board)}});
    engine.load(QUrl("qrc:/src/Main.qml"));
}
}

class BoardTest : public QObject {
    Q_OBJECT

private slots:
    void detection()
    {
        QTemporaryDir dir;
        const QString image = dir.filePath("picture");
        QImage pixels(80, 40, QImage::Format_RGB32);
        pixels.fill(Qt::red);
        QVERIFY(pixels.save(image, "PNG"));
        QCOMPARE(inspectFile(image, {}, 0).kind, MediaKind::Image);
        QCOMPARE(inspectFile(image, {}, 0).size, QSizeF(320, 160));
        QCOMPARE(inspectFile(dir.filePath("clip.webm"), {}, 0).kind, MediaKind::Video);
        QCOMPARE(inspectFile(dir.filePath("note.txt"), {}, 0).kind, MediaKind::Text);
    }

    void zoomKeepsPoint()
    {
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        board->pan({17, -31});
        const QPointF pointer(253, 90);
        const QPointF original = pointer - board->offset();
        board->zoom(pointer, 2);
        QCOMPARE(board->scale(), 2);
        QCOMPARE((pointer - board->offset()) / board->scale(), original);
        board->zoom(pointer, 100);
        QCOMPARE(board->scale(), 6);
        QCOMPARE((pointer - board->offset()) / board->scale(), original);
    }

    void persistence()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("attachment.bin");
        QVERIFY(writeFile(path, "original"));
        {
            auto board = openBoard(dir.path());
            QVERIFY(board);
            board->importFiles({QUrl("https://example.invalid/file"), QUrl::fromLocalFile(path)}, {51, 70});
            QCOMPARE(board->rowCount(), 1);
            board->importFiles({QUrl::fromLocalFile(path)}, {5, 7});
            board->select(0);
            board->resize(0, {440, 160}, {54, 72});
            board->pan({7, 11});
            board->zoom({0, 0}, 2);
        }
        {
            auto board = openBoard(dir.path());
            QVERIFY(board);
            QCOMPARE(board->rowCount(), 2);
            QCOMPARE(board->scale(), 2);
            QCOMPARE(board->offset(), QPointF(14, 22));
            const auto roles = board->roleNames();
            const auto first = board->index(0);
            QCOMPARE(first.data(roles.key("cardX")).toDouble(), 54);
            QCOMPARE(first.data(roles.key("cardHeight")).toDouble(), 160);
            QVERIFY(first.data(roles.key("depth")).toInt() > board->index(1).data(roles.key("depth")).toInt());
            board->select(0);
            board->removeSelected();
            QCOMPARE(readFile(path), QByteArray("original"));
        }
        QVERIFY(QFile::remove(path));
        auto board = openBoard(dir.path());
        QVERIFY(board);
        QCOMPARE(board->rowCount(), 1);
        QVERIFY(!board->index(0).data(board->roleNames().key("present")).toBool());

        for (const bool windowRunning : {false, true}) {
            removeFromCommandLine(windowRunning);
            if (QTest::currentTestFailed())
                return;
        }
    }

    void textPersistence()
    {
        QTemporaryDir dir;
        QString path;
        {
            auto board = openBoard(dir.path());
            QVERIFY(board);
            QGuiApplication::clipboard()->setText(" \n ");
            board->paste({42, 52});
            QCOMPARE(board->rowCount(), 0);
            QGuiApplication::clipboard()->setText("one\ntwo\n");
            board->paste({42, 52});
            QCOMPARE(board->rowCount(), 1);
            path = board->index(0).data(board->roleNames().key("sourceUrl")).toUrl().toLocalFile();
            QCOMPARE(QFileInfo(path).absolutePath(), dir.filePath("notes"));
            QCOMPARE(readFile(path), QByteArray("one\ntwo\n"));
            board->resize(0, {20, 32}, {43, 53});
        }
        auto board = openBoard(dir.path());
        QVERIFY(board);
        QCOMPARE(board->rowCount(), 1);
        const auto index = board->index(0);
        const auto roles = board->roleNames();
        QCOMPARE(index.data(roles.key("cardText")).toString(), QString("one\ntwo\n"));
        QCOMPARE(index.data(roles.key("cardWidth")).toDouble(), 20);
        QCOMPARE(index.data(roles.key("cardX")).toDouble(), 43);
        board->select(0);
        board->removeSelected();
        QCOMPARE(board->rowCount(), 0);
        QVERIFY(!QFile::exists(path));
    }

    void noteWatch()
    {
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        const QString managed = dir.filePath("notes/incoming.md");
        QVERIFY(writeFile(managed, "first"));
        QTRY_COMPARE(board->rowCount(), 1);
        board->importFiles({QUrl::fromLocalFile(managed)}, {});
        QCOMPARE(board->rowCount(), 1);

        QSaveFile replacement(managed);
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        QCOMPARE(replacement.write("second"), 6);
        QVERIFY(replacement.commit());
        const int text = board->roleNames().key("cardText");
        QTRY_COMPARE(board->index(0).data(text).toString(), QString("second"));
        QVERIFY(writeFile(managed, "third"));
        QTRY_COMPARE(board->index(0).data(text).toString(), QString("third"));
        QVERIFY(writeFile(managed, " \n\t"));
        QTRY_COMPARE(board->rowCount(), 0);
        QVERIFY(!QFile::exists(managed));

        const QString external = dir.filePath("external.txt");
        QVERIFY(writeFile(external, "external"));
        board->importFiles({QUrl::fromLocalFile(external)}, {});
        QCOMPARE(board->rowCount(), 1);
        board->removeSelected();
        QCOMPARE(readFile(external), QByteArray("external"));
        board->importFiles({QUrl::fromLocalFile(external)}, {});
        QVERIFY(writeFile(external, " \n"));
        QTRY_COMPARE(board->rowCount(), 0);
        QVERIFY(QFile::exists(external));
        QVERIFY(writeFile(external, "external"));
        board->importFiles({QUrl::fromLocalFile(external)}, {});
        QCOMPARE(board->rowCount(), 1);
        QVERIFY(QFile::remove(external));
        QTRY_COMPARE(board->rowCount(), 0);
    }

    void editorCommand()
    {
        const QString path = "/tmp/a %f note.md";
        QCOMPARE(textEditorCommand({}, path), QStringList({"xdg-open", path}));
        QCOMPARE(textEditorCommand("editor --wait", path), QStringList({"editor", "--wait", path}));
        QCOMPARE(textEditorCommand("\"my editor\" --file=%f \"%f\"", path),
                 QStringList({"my editor", "--file=" + path, path}));
    }

    void pasteTextFallbacks_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::newRow("utf-8 text only") << "utf8";
        QTest::newRow("remote url with text") << "url";
        QTest::newRow("empty image with text") << "image";
    }

    void pasteTextFallbacks()
    {
        QFETCH(QString, kind);
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        auto *data = new QMimeData;
        if (kind == "utf8") {
            data->setData("text/plain;charset=utf-8", "caf\xc3\xa9");
        } else if (kind == "url") {
            data->setUrls({QUrl("https://example.invalid/page")});
            data->setText("café");
        } else {
            data->setImageData(QImage());
            data->setText("café");
        }
        QGuiApplication::clipboard()->setMimeData(data);
        board->paste({12, 34});
        QCOMPARE(board->rowCount(), 1);
        QCOMPARE(board->index(0).data(board->roleNames().key("cardText")).toString(), QString("café"));
        QCOMPARE(QDir(dir.filePath("notes")).entryList({"*.md"}).size(), 1);
    }

    void corruptionAndFutureVersion()
    {
        QTemporaryDir dir;
        const QString state = dir.filePath("board.json");
        const QString note = dir.filePath("note.txt");
        QVERIFY(writeFile(note, "test"));
        QVERIFY(writeFile(state, "{broken"));
        {
            auto board = openBoard(dir.path());
            QVERIFY(board);
            QCOMPARE(board->rowCount(), 0);
            const auto backups = QDir(dir.path()).entryList({"board.json.corrupt-*"});
            QCOMPARE(backups.size(), 1);
            QCOMPARE(readFile(dir.filePath(backups.first())), QByteArray("{broken"));
            board->importFiles({QUrl::fromLocalFile(note)}, {});
            QVERIFY(QJsonDocument::fromJson(readFile(state)).isObject());
        }
        const QByteArray future("{\"version\":3,\"cards\":[]}");
        QVERIFY(writeFile(state, future));
        QVERIFY(std::holds_alternative<StartupError>(Board::open(dir.path())));
        QCOMPARE(readFile(state), future);
    }

    void secondInstanceActivatesAndForwardsFiles()
    {
        const QString app = qEnvironmentVariable("PINBOARD_APP");
        QVERIFY(!app.isEmpty());
        const QString state = appStateDirectory();
        QVERIFY(QDir(state).removeRecursively());
        auto claim = SingleInstance::claim(state, {});
        auto *instance = std::get_if<std::unique_ptr<SingleInstance>>(&claim);
        QVERIFY(instance);
        auto board = openBoard(state);
        QVERIFY(board);
        QQmlApplicationEngine engine;
        loadUI(engine, *board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        connect(instance->get(), &SingleInstance::activated, window,
                [window, &board](const QStringList &files) { activateBoard(*window, *board, files); });

        QTemporaryDir files;
        QVERIFY(files.isValid());
        const QString file = files.filePath("attachment.bin");
        QVERIFY(writeFile(file, "attachment"));
        QWindow other;
        other.show();
        other.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &other);

        QProcess child;
        child.setWorkingDirectory(files.path());
        child.start(app, {"attachment.bin"});
        QVERIFY(child.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 5000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QTRY_COMPARE(QGuiApplication::focusWindow(), window);
        QTRY_COMPARE(board->rowCount(), 1);
        QCOMPARE(board->index(0).data(board->roleNames().key("sourceUrl")).toUrl(), QUrl::fromLocalFile(file));

        other.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &other);
        child.start(app, {});
        QVERIFY(child.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 5000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QTRY_COMPARE(QGuiApplication::focusWindow(), window);
        QCOMPARE(board->rowCount(), 1);

        const QString kept = files.filePath("kept.bin");
        QVERIFY(writeFile(kept, "kept"));
        board->importFiles({QUrl::fromLocalFile(kept)}, {});
        connect(instance->get(), &SingleInstance::removeRequested, board.get(), &Board::removePaths);
        QSignalSpy activated(instance->get(), &SingleInstance::activated);
        other.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &other);
        child.start(app, {"--remove", "attachment.bin"});
        QVERIFY(child.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 5000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QTRY_COMPARE(board->rowCount(), 1);
        QCOMPARE(board->index(0).data(board->roleNames().key("sourceUrl")).toUrl(), QUrl::fromLocalFile(kept));
        QCOMPARE(savedPaths(state), QStringList{kept});
        QCOMPARE(readFile(file), QByteArray("attachment"));
        QVERIFY(activated.isEmpty());
        QCOMPARE(QGuiApplication::focusWindow(), &other);
    }

    void staleInstanceRecovered()
    {
        const QString app = qEnvironmentVariable("PINBOARD_APP");
        QVERIFY(!app.isEmpty());
        const QString state = appStateDirectory();
        QVERIFY(QDir(state).removeRecursively());
        const QString socketPath = instanceServerName(state);

        QProcess child;
        child.start(app, {});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY(canConnect(state));
        child.kill();
        QVERIFY(child.waitForFinished());
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);
        QVERIFY(QFile::exists(QDir(state).filePath("board.lock")));
        QVERIFY(QFile::exists(socketPath));

        auto claim = SingleInstance::claim(state, {});
        auto *instance = std::get_if<std::unique_ptr<SingleInstance>>(&claim);
        QVERIFY(instance);
        QSignalSpy activated(instance->get(), &SingleInstance::activated);
        QTemporaryDir files;
        QVERIFY(files.isValid());
        const QString file = files.filePath("attachment.bin");
        QVERIFY(writeFile(file, "attachment"));
        child.setWorkingDirectory(files.path());
        child.start(app, {"attachment.bin"});
        QVERIFY(child.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 5000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QTRY_COMPARE(activated.size(), 1);
        QCOMPARE(activated.first().first().toStringList(), QStringList{file});
    }

    void longStateDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString state = dir.filePath(QString("a-long-state-path-segment/").repeated(13) + "pinboard");
        QVERIFY(state.size() >= 300);
        auto claim = SingleInstance::claim(state, {});
        auto *instance = std::get_if<std::unique_ptr<SingleInstance>>(&claim);
        QVERIFY(instance);
        QVERIFY(instanceServerName(state).toUtf8().size() <= 107);

        QSignalSpy activated(instance->get(), &SingleInstance::activated);
        QVERIFY(std::holds_alternative<Forwarded>(SingleInstance::claim(state, {"/x"})));
        QTRY_COMPARE(activated.size(), 1);
        QCOMPARE(activated.first().first().toStringList(), QStringList{"/x"});
    }

    void startupFailures_data()
    {
        QTest::addColumn<bool>("futureVersion");
        QTest::newRow("state home is a file") << false;
        QTest::newRow("future board version") << true;
    }

    void startupFailures()
    {
        QFETCH(bool, futureVersion);
        const QString app = qEnvironmentVariable("PINBOARD_APP");
        QVERIFY(!app.isEmpty());
        const QString state = appStateDirectory();
        QVERIFY(QDir(state).removeRecursively());
        const QString boardPath = QDir(state).filePath("board.json");
        const QByteArray future(R"({"version":3,"cards":[]})");
        auto environment = QProcessEnvironment::systemEnvironment();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        if (futureVersion) {
            QVERIFY(QDir().mkpath(state));
            QVERIFY(writeFile(boardPath, future));
        } else {
            const QString blockedHome = dir.filePath("state-file");
            QVERIFY(writeFile(blockedHome, "file"));
            environment.insert("XDG_STATE_HOME", blockedHome);
        }

        QProcess child;
        child.setProcessEnvironment(environment);
        child.start(app, {});
        QVERIFY(child.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 5000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 1);
        QVERIFY(!child.readAllStandardError().trimmed().isEmpty());
        if (futureVersion)
            QCOMPARE(readFile(boardPath), future);
    }

    void uiWorkflow()
    {
        QTemporaryDir dir;
        const QString note = dir.filePath("note.txt");
        QVERIFY(writeFile(note, "test"));
        auto board = openBoard(dir.path());
        QVERIFY(board);
        QQmlApplicationEngine engine;
        loadUI(engine, *board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *files = new QMimeData;
        files->setUrls({QUrl::fromLocalFile(note), QUrl("https://example.invalid/ignore")});
        QGuiApplication::clipboard()->setMimeData(files);
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(board->rowCount(), 1);

        QImage image(80, 40, QImage::Format_RGB32);
        image.fill(Qt::red);
        QGuiApplication::clipboard()->setImage(image);
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(board->rowCount(), 2);
        QCOMPARE(QDir(dir.filePath("assets")).entryList({"*.png"}).size(), 1);

        const auto roles = board->roleNames();
        const auto card = board->index(1);
        const QPoint start(560, 410);
        const QPoint moved = start + QPoint(30, 20);
        const double x = card.data(roles.key("cardX")).toDouble();
        const double y = card.data(roles.key("cardY")).toDouble();
        QTest::mousePress(window, Qt::LeftButton, {}, start);
        QTest::mouseMove(window, moved);
        QTest::mouseRelease(window, Qt::LeftButton, {}, moved);
        QCOMPARE(card.data(roles.key("cardX")).toDouble(), x + 30);
        QCOMPARE(card.data(roles.key("cardY")).toDouble(), y + 20);

        QPoint grip;
        if (auto *content = window->contentItem()) {
            const auto findGrip = [&](auto &&self, QQuickItem *item) -> QQuickItem * {
                if (item->isVisible() && item->property("modelData").toInt() == Qt::BottomRightCorner
                    && item->property("modelData").isValid())
                    return item;
                for (auto *child : item->childItems()) {
                    if (auto *result = self(self, child))
                        return result;
                }
                return nullptr;
            };
            auto *item = findGrip(findGrip, content);
            QVERIFY(item);
            grip = item->mapToScene({item->width() / 2, item->height() / 2}).toPoint();
        }
        QTest::mousePress(window, Qt::LeftButton, {}, grip);
        QTest::mouseMove(window, grip + QPoint(40, 20));
        QTest::mouseRelease(window, Qt::LeftButton, {}, grip + QPoint(40, 20));
        QCOMPARE(card.data(roles.key("cardWidth")).toDouble(), 360);
        QCOMPARE(card.data(roles.key("cardHeight")).toDouble(), 180);

        QTest::mousePress(window, Qt::MiddleButton, {}, {200, 200});
        QTest::mouseMove(window, {225, 240});
        QTest::mouseMove(window, {250, 260});
        QTest::mouseRelease(window, Qt::MiddleButton, {}, {250, 260});
        QVERIFY(board->offset().x() > 0);
        QVERIFY(board->offset().y() > 0);

        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_COMPARE(board->rowCount(), 1);
        QCOMPARE(QDir(dir.filePath("assets")).entryList({"*.png"}).size(), 1);
        QCOMPARE(readFile(note), QByteArray("test"));

        QMimeData droppedFiles;
        droppedFiles.setUrls({QUrl::fromLocalFile(note)});
        const QPoint dropPoint(120, 200);
        QDragEnterEvent enter(dropPoint, Qt::CopyAction, &droppedFiles,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(dropPoint, Qt::CopyAction, &droppedFiles, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &drop);
        QCOMPARE(board->rowCount(), 2);
        QCOMPARE(board->index(1).data(roles.key("sourceUrl")).toUrl(), QUrl::fromLocalFile(note));
    }

    void viewportControls()
    {
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        QQmlApplicationEngine engine;
        loadUI(engine, *board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(window->color().alpha(), 0);

        const auto worldPoint = [&](QPointF screen) { return (screen - board->offset()) / board->scale(); };
        const QPointF pointer(240, 220);
        const QPointF before = worldPoint(pointer);
        QWheelEvent wheel(pointer, window->mapToGlobal(pointer.toPoint()), {}, {0, 120},
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        QCOMPARE(board->scale(), 1.15);
        QVERIFY(qFuzzyCompare(worldPoint(pointer), before));

        QPointingDevice waylandTouchPad("touchpad", 1, QInputDevice::DeviceType::TouchPad,
                                        QPointingDevice::PointerType::Finger,
                                        QInputDevice::Capability::Position, 10, 0);
        QWheelEvent waylandWheel(pointer, window->mapToGlobal(pointer.toPoint()), {0, 15}, {0, 120},
                                 Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false,
                                 Qt::MouseEventNotSynthesized, &waylandTouchPad);
        QCoreApplication::sendEvent(window, &waylandWheel);
        QVERIFY(qFuzzyCompare(board->scale(), 1.15 * 1.15));
        QVERIFY(qFuzzyCompare(worldPoint(pointer), before));
        board->zoomTo(pointer, 1.15);
        QVERIFY(qFuzzyCompare(board->scale(), 1.15));

        const QPointF center(window->width() / 2.0, window->height() / 2.0);
        const QPointF centerBefore = worldPoint(center);
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
        QVERIFY(qFuzzyCompare(board->scale(), 1.15 * 1.15));
        QVERIFY(qFuzzyCompare(worldPoint(center), centerBefore));
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        QVERIFY(qFuzzyCompare(board->scale(), 1.15));
        QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(board->scale(), 1.0);
        QVERIFY(qFuzzyCompare(worldPoint(center), centerBefore));

        auto *zoomButton = window->findChild<QQuickItem *>("zoomButton");
        QVERIFY(zoomButton);
        QVERIFY(!zoomButton->isVisible());
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_VERIFY(zoomButton->isVisible());
        QCOMPARE(zoomButton->property("text").toString(), QString("87%"));
        QTest::mouseClick(window, Qt::LeftButton, {},
                          zoomButton->mapToScene({zoomButton->width() / 2, zoomButton->height() / 2}).toPoint());
        QCOMPARE(board->scale(), 1.0);
        QTRY_VERIFY(!zoomButton->isVisible());

        const QPointingDevice *touchpad = QPointingDevice::primaryPointingDevice();
        const auto gesture = [&](Qt::NativeGestureType type, double value) {
            QNativeGestureEvent event(type, touchpad, 2, pointer, pointer,
                                      window->mapToGlobal(pointer.toPoint()), value, {});
            QCoreApplication::sendEvent(window, &event);
        };
        gesture(Qt::BeginNativeGesture, 0);
        gesture(Qt::ZoomNativeGesture, 0.5);
        gesture(Qt::EndNativeGesture, 0);
        QVERIFY(qFuzzyCompare(board->scale(), 1.5));
    }

    void finiteAnimation_data()
    {
        QTest::addColumn<int>("loops");
        QTest::newRow("no repeat metadata") << -1;
        QTest::newRow("finite repeat metadata") << 1;
    }

    void finiteAnimation()
    {
        QFETCH(int, loops);
        const QString fixtures = qEnvironmentVariable("PINBOARD_ANIMATION_DIR");
        QVERIFY(!fixtures.isEmpty());
        const QString gif = QDir(fixtures).filePath(QString("loop-%1.gif").arg(loops));
        QCOMPARE(inspectFile(gif, {}, 0).kind, MediaKind::Animation);
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        board->importFiles({QUrl::fromLocalFile(gif)}, {80, 80});
        QQmlApplicationEngine engine;
        loadUI(engine, *board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto frameColor = [&] {
            const QImage frame = window->grabWindow();
            return frame.isNull() ? QColor() : frame.pixelColor(140, 150);
        };
        const auto blue = [&] { const auto c = frameColor(); return c.blue() > 180 && c.red() < 70; };
        const auto red = [&] { const auto c = frameColor(); return c.red() > 180 && c.blue() < 70; };
        for (int i = 0; i < 3; ++i) {
            QTRY_VERIFY_WITH_TIMEOUT(blue(), 2200);
            QTRY_VERIFY_WITH_TIMEOUT(red(), 2200);
        }
    }

    void waylandVideo()
    {
        const QString video = qEnvironmentVariable("PINBOARD_VIDEO_FIXTURE");
        QVERIFY(!video.isEmpty());
        QTemporaryDir dir;
        auto board = openBoard(dir.path());
        QVERIFY(board);
        board->importFiles({QUrl::fromLocalFile(video)}, {80, 80});
        QQmlApplicationEngine engine;
        loadUI(engine, *board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *item = window->findChild<VideoItem *>();
        if (!item) {
            const auto findVideo = [&](auto &&self, QQuickItem *parent) -> VideoItem * {
                if (auto *videoItem = qobject_cast<VideoItem *>(parent))
                    return videoItem;
                for (auto *child : parent->childItems()) {
                    if (auto *result = self(self, child))
                        return result;
                }
                return nullptr;
            };
            item = findVideo(findVideo, window->contentItem());
        }
        QVERIFY(item);
        QTRY_VERIFY(item->playing());
        QVERIFY(item->muted());
        const QPoint sample = item->mapToScene({100, 60}).toPoint();
        const auto redFrame = [&] {
            const QImage frame = window->grabWindow();
            if (frame.isNull())
                return false;
            const QColor pixel = frame.pixelColor(sample);
            return pixel.red() > 180 && pixel.green() < 70 && pixel.blue() < 70;
        };
        QTRY_VERIFY_WITH_TIMEOUT(redFrame(), 8000);
        QTest::qWait(1500);
        QVERIFY(item->playing());
        QVERIFY(redFrame());

        const auto clickButton = [&](const char *name) {
            const auto findItem = [&](auto &&self, QQuickItem *parent) -> QQuickItem * {
                if (parent->objectName() == QLatin1StringView(name))
                    return parent;
                for (auto *child : parent->childItems()) {
                    if (auto *result = self(self, child))
                        return result;
                }
                return nullptr;
            };
            auto *button = findItem(findItem, window->contentItem());
            if (!button)
                return false;
            const QPoint position = button->mapToScene({button->width() / 2,
                                                       button->height() / 2}).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, {}, position);
            return true;
        };
        QVERIFY(clickButton("playbackButton"));
        QTRY_VERIFY(!item->playing());
        QVERIFY(clickButton("muteButton"));
        QTRY_VERIFY(!item->muted());
        QVERIFY(clickButton("muteButton"));
        QTRY_VERIFY(item->muted());
        QVERIFY(clickButton("playbackButton"));
        QTRY_VERIFY(item->playing());
    }

private:
    void removeFromCommandLine(bool windowRunning)
    {
        const QString app = qEnvironmentVariable("PINBOARD_APP");
        QVERIFY(!app.isEmpty());
        const QString state = appStateDirectory();
        QVERIFY(QDir(state).removeRecursively());
        QTemporaryDir files;
        QVERIFY(files.isValid());

        QProcess remover;
        auto environment = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DISPLAY", "QT_QPA_PLATFORM"})
            environment.remove(name);
        remover.setProcessEnvironment(environment);
        remover.setWorkingDirectory(files.path());
        const auto remove = [&](const QStringList &paths) {
            remover.start(app, QStringList{"--remove"} + paths);
            return remover.waitForFinished() && remover.exitStatus() == QProcess::NormalExit
                && remover.exitCode() == 0;
        };
        QVERIFY2(remove({}), remover.readAllStandardError());
        QVERIFY(!QDir(state).exists());

        const QString external = files.filePath("external.md");
        const QString picture = files.filePath("picture.png");
        const QString kept = files.filePath("kept.bin");
        const QString last = files.filePath("last.bin");
        for (const auto &path : {external, picture, kept, last})
            QVERIFY(writeFile(path, path.toUtf8()));
        const QString note = QDir(state).filePath("notes/owned.md");
        QVERIFY(QDir().mkpath(QFileInfo(note).path()));
        QVERIFY(writeFile(note, "owned"));
        {
            auto board = openBoard(state);
            QVERIFY(board);
            board->importFiles({QUrl::fromLocalFile(picture), QUrl::fromLocalFile(kept), QUrl::fromLocalFile(external),
                                QUrl::fromLocalFile(picture), QUrl::fromLocalFile(last)}, {});
        }
        QCOMPARE(savedPaths(state), QStringList({note, picture, kept, external, picture, last}));

        QProcess window;
        if (windowRunning) {
            window.start(app, {});
            QVERIFY(window.waitForStarted());
            QTRY_VERIFY(canConnect(state));
        }
        for (int run = 0; run < 2; ++run) {
            QVERIFY2(remove({"./external.md", "picture.png", note, "absent.bin"}), remover.readAllStandardError());
            QTRY_COMPARE(savedPaths(state), QStringList({kept, last}));
            QVERIFY(!QFile::exists(note));
            QCOMPARE(readFile(external), external.toUtf8());
            QCOMPARE(readFile(picture), picture.toUtf8());
        }
        if (windowRunning) {
            window.kill();
            QVERIFY(window.waitForFinished());
        }

        auto claim = SingleInstance::claim(state, {last}, InstanceCommand::Remove);
        auto *concurrent = std::get_if<std::unique_ptr<SingleInstance>>(&claim);
        QVERIFY(concurrent);
        remover.start(app, {"--remove", last});
        QVERIFY(!remover.waitForFinished(300));
        concurrent->reset();
        QVERIFY(remover.waitForFinished());
        QCOMPARE(remover.exitCode(), 0);
        QCOMPARE(savedPaths(state), QStringList{kept});
    }
};

int main(int argc, char **argv)
{
    QTemporaryDir xdg;
    if (!xdg.isValid())
        return 1;
    for (const QByteArray name : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME",
                                  "XDG_STATE_HOME"}) {
        const QString path = xdg.filePath(QString::fromLatin1(name));
        if (!QDir().mkpath(path))
            return 1;
        qputenv(name, path.toUtf8());
    }
    if (qEnvironmentVariableIsEmpty("PINBOARD_VIDEO_FIXTURE")) {
        const QString runtime = xdg.filePath("runtime");
        if (!QDir().mkpath(runtime)
            || !QFile::setPermissions(runtime, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                              | QFileDevice::ExeOwner))
            return 1;
        qputenv("XDG_RUNTIME_DIR", runtime.toUtf8());
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    registerMediaItems();
    BoardTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "board-test.moc"
