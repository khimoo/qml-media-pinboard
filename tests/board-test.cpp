#include "board.h"
#include "video.h"

#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QSaveFile>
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
        Board board(dir.path());
        board.pan({17, -31});
        const QPointF pointer(253, 90);
        const QPointF original = pointer - board.offset();
        board.zoom(pointer, 2);
        QCOMPARE(board.scale(), 2);
        QCOMPARE((pointer - board.offset()) / board.scale(), original);
        board.zoom(pointer, 100);
        QCOMPARE(board.scale(), 6);
        QCOMPARE((pointer - board.offset()) / board.scale(), original);
    }

    void persistenceAndLock()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("attachment.bin");
        QVERIFY(writeFile(path, "original"));
        {
            Board board(dir.path());
            board.importFiles({QUrl("https://example.invalid/file"), QUrl::fromLocalFile(path)}, {51, 70});
            QCOMPARE(board.rowCount(), 1);
            board.importFiles({QUrl::fromLocalFile(path)}, {5, 7});
            board.select(0);
            board.resize(0, {440, 160}, {54, 72});
            board.pan({7, 11});
            board.zoom({0, 0}, 2);
            const auto saved = readFile(dir.filePath("board.json"));
            Board competitor(dir.path());
            QCOMPARE(competitor.rowCount(), 2);
            competitor.select(0);
            competitor.removeSelected();
            QCOMPARE(readFile(dir.filePath("board.json")), saved);
        }
        {
            Board board(dir.path());
            QCOMPARE(board.rowCount(), 2);
            QCOMPARE(board.scale(), 2);
            QCOMPARE(board.offset(), QPointF(14, 22));
            const auto roles = board.roleNames();
            const auto first = board.index(0);
            QCOMPARE(first.data(roles.key("cardX")).toDouble(), 54);
            QCOMPARE(first.data(roles.key("cardHeight")).toDouble(), 160);
            QVERIFY(first.data(roles.key("depth")).toInt() > board.index(1).data(roles.key("depth")).toInt());
            board.select(0);
            board.removeSelected();
            QCOMPARE(readFile(path), QByteArray("original"));
        }
        QVERIFY(QFile::remove(path));
        Board board(dir.path());
        QCOMPARE(board.rowCount(), 1);
        QVERIFY(!board.index(0).data(board.roleNames().key("present")).toBool());
    }

    void textPersistence()
    {
        QTemporaryDir dir;
        QString path;
        {
            Board board(dir.path());
            QGuiApplication::clipboard()->setText(" \n ");
            board.paste({42, 52});
            QCOMPARE(board.rowCount(), 0);
            QGuiApplication::clipboard()->setText("one\ntwo\n");
            board.paste({42, 52});
            QCOMPARE(board.rowCount(), 1);
            path = board.index(0).data(board.roleNames().key("sourceUrl")).toUrl().toLocalFile();
            QCOMPARE(QFileInfo(path).absolutePath(), dir.filePath("notes"));
            QCOMPARE(readFile(path), QByteArray("one\ntwo\n"));
            board.resize(0, {20, 32}, {43, 53});
        }
        Board board(dir.path());
        QCOMPARE(board.rowCount(), 1);
        const auto index = board.index(0);
        const auto roles = board.roleNames();
        QCOMPARE(index.data(roles.key("cardText")).toString(), QString("one\ntwo\n"));
        QCOMPARE(index.data(roles.key("cardWidth")).toDouble(), 20);
        QCOMPARE(index.data(roles.key("cardX")).toDouble(), 43);
        board.select(0);
        board.removeSelected();
        QCOMPARE(board.rowCount(), 0);
        QVERIFY(!QFile::exists(path));
    }

    void noteWatch()
    {
        QTemporaryDir dir;
        Board board(dir.path());
        const QString managed = dir.filePath("notes/incoming.md");
        QVERIFY(writeFile(managed, "first"));
        QTRY_COMPARE(board.rowCount(), 1);
        board.importFiles({QUrl::fromLocalFile(managed)}, {});
        QCOMPARE(board.rowCount(), 1);

        QSaveFile replacement(managed);
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        QCOMPARE(replacement.write("second"), 6);
        QVERIFY(replacement.commit());
        const int text = board.roleNames().key("cardText");
        QTRY_COMPARE(board.index(0).data(text).toString(), QString("second"));
        QVERIFY(writeFile(managed, "third"));
        QTRY_COMPARE(board.index(0).data(text).toString(), QString("third"));
        QVERIFY(writeFile(managed, " \n\t"));
        QTRY_COMPARE(board.rowCount(), 0);
        QVERIFY(!QFile::exists(managed));

        const QString external = dir.filePath("external.txt");
        QVERIFY(writeFile(external, "external"));
        board.importFiles({QUrl::fromLocalFile(external)}, {});
        QCOMPARE(board.rowCount(), 1);
        board.removeSelected();
        QCOMPARE(readFile(external), QByteArray("external"));
        board.importFiles({QUrl::fromLocalFile(external)}, {});
        QVERIFY(writeFile(external, " \n"));
        QTRY_COMPARE(board.rowCount(), 0);
        QVERIFY(QFile::exists(external));
        QVERIFY(writeFile(external, "external"));
        board.importFiles({QUrl::fromLocalFile(external)}, {});
        QCOMPARE(board.rowCount(), 1);
        QVERIFY(QFile::remove(external));
        QTRY_COMPARE(board.rowCount(), 0);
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
        Board board(dir.path());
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
        board.paste({12, 34});
        QCOMPARE(board.rowCount(), 1);
        QCOMPARE(board.index(0).data(board.roleNames().key("cardText")).toString(), QString("café"));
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
            Board board(dir.path());
            QCOMPARE(board.rowCount(), 0);
            const auto backups = QDir(dir.path()).entryList({"board.json.corrupt-*"});
            QCOMPARE(backups.size(), 1);
            QCOMPARE(readFile(dir.filePath(backups.first())), QByteArray("{broken"));
            board.importFiles({QUrl::fromLocalFile(note)}, {});
            QVERIFY(QJsonDocument::fromJson(readFile(state)).isObject());
        }
        const QByteArray future("{\"version\":3,\"cards\":[]}");
        QVERIFY(writeFile(state, future));
        {
            Board board(dir.path());
            board.importFiles({QUrl::fromLocalFile(note)}, {});
            board.pan({8, 9});
            QCOMPARE(readFile(state), future);
        }
    }

    void uiWorkflow()
    {
        QTemporaryDir dir;
        const QString note = dir.filePath("note.txt");
        QVERIFY(writeFile(note, "test"));
        Board board(dir.path());
        QQmlApplicationEngine engine;
        loadUI(engine, board);
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *files = new QMimeData;
        files->setUrls({QUrl::fromLocalFile(note), QUrl("https://example.invalid/ignore")});
        QGuiApplication::clipboard()->setMimeData(files);
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(board.rowCount(), 1);

        QImage image(80, 40, QImage::Format_RGB32);
        image.fill(Qt::red);
        QGuiApplication::clipboard()->setImage(image);
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(board.rowCount(), 2);
        QCOMPARE(QDir(dir.filePath("assets")).entryList({"*.png"}).size(), 1);

        const auto roles = board.roleNames();
        const auto card = board.index(1);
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
        QVERIFY(board.offset().x() > 0);
        QVERIFY(board.offset().y() > 0);

        const QPointF pointer(240, 220);
        QWheelEvent wheel(pointer, window->mapToGlobal(pointer.toPoint()), {}, {0, 120},
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        QTRY_COMPARE(board.scale(), 1.15);

        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_COMPARE(board.rowCount(), 1);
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
        QCOMPARE(board.rowCount(), 2);
        QCOMPARE(board.index(1).data(roles.key("sourceUrl")).toUrl(), QUrl::fromLocalFile(note));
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
        Board board(dir.path());
        board.importFiles({QUrl::fromLocalFile(gif)}, {80, 80});
        QQmlApplicationEngine engine;
        loadUI(engine, board);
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
        Board board(dir.path());
        board.importFiles({QUrl::fromLocalFile(video)}, {80, 80});
        QQmlApplicationEngine engine;
        loadUI(engine, board);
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
