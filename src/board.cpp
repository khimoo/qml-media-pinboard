#include "board.h"

#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QMimeDatabase>
#include <QProcess>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
enum Role { Source = Qt::UserRole, Name, Kind, Present, CardX, CardY, Width, Height, Depth, CardText };
constexpr double minScale = 0.15;
constexpr double maxScale = 6;
constexpr double maxSize = 10000;

bool validPoint(QPointF p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y());
}

bool validSize(QSizeF s)
{
    return s.width() > 0 && s.height() > 0
        && s.width() <= maxSize && s.height() <= maxSize;
}

double number(const QJsonObject &object, const QString &key)
{
    return object.value(key).toDouble(std::numeric_limits<double>::quiet_NaN());
}

bool isTextFile(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == "md" || suffix == "txt";
}

std::optional<QString> readText(const QString &path)
{
    QFile file(path);
    if (!QFileInfo(path).isFile())
        return QString();
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const auto bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return std::nullopt;
    return QString::fromUtf8(bytes);
}

QString uuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
}

Card inspectFile(const QString &path, QPointF position, int depth)
{
    if (isTextFile(path))
        return {path, MediaKind::Text, position, {280, 180}, depth};

    QImageReader reader(path);
    const QSize intrinsic = reader.size();
    if (reader.canRead()) {
        const auto kind = reader.supportsAnimation() ? MediaKind::Animation : MediaKind::Image;
        QSizeF size = intrinsic.isEmpty() ? QSizeF(240, 180) : QSizeF(intrinsic);
        size.scale(QSizeF(320, 240), Qt::KeepAspectRatio);
        return {path, kind, position, size, depth};
    }

    const auto mime = QMimeDatabase().mimeTypeForFile(path);
    if (mime.name().startsWith("video/") || mime.name() == "application/ogg")
        return {path, MediaKind::Video, position, {320, 180}, depth};

    return {path, MediaKind::File, position, {220, 80}, depth};
}

QPointF zoomOffset(QPointF offset, QPointF pointer, double oldScale, double newScale)
{
    return pointer - (pointer - offset) * (newScale / oldScale);
}

QStringList textEditorCommand(const QString &command, const QString &path)
{
    QStringList words = QProcess::splitCommand(command.trimmed().isEmpty() ? "xdg-open" : command);
    if (words.isEmpty())
        return {};
    bool hasPlaceholder = false;
    for (QString &word : words) {
        if (word.contains("%f")) {
            hasPlaceholder = true;
            word.replace("%f", path);
        }
    }
    if (!hasPlaceholder)
        words.append(path);
    return words;
}

std::variant<std::unique_ptr<Board>, StartupError> Board::open(QString directory, QString textEditor)
{
    auto board = std::unique_ptr<Board>(new Board(std::move(directory), std::move(textEditor)));
    if (auto error = board->load())
        return StartupError{*error};
    if (!QDir().mkpath(board->notesDirectory()))
        board->setStatus(tr("Could not create the notes directory."));
    board->refreshTextCards();
    return board;
}

Board::Board(QString directory, QString textEditor)
    : directory_(QDir(directory).absolutePath()), textEditor_(std::move(textEditor))
{
    refreshTimer_.setSingleShot(true);
    refreshTimer_.setInterval(80);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] { refreshTimer_.start(); });
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { refreshTimer_.start(); });
    connect(&refreshTimer_, &QTimer::timeout, this, &Board::refreshTextCards);
}

int Board::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : cards_.size();
}

QHash<int, QByteArray> Board::roleNames() const
{
    return {{Source, "sourceUrl"}, {Name, "fileName"}, {Kind, "mediaKind"},
            {Present, "present"}, {CardX, "cardX"}, {CardY, "cardY"},
            {Width, "cardWidth"}, {Height, "cardHeight"}, {Depth, "depth"}, {CardText, "cardText"}};
}

QVariant Board::data(const QModelIndex &index, int role) const
{
    if (!has(index.row()))
        return {};
    const auto &card = cards_[index.row()];
    switch (role) {
    case Source: return QUrl::fromLocalFile(card.path);
    case Name: return QFileInfo(card.path).fileName();
    case Kind: return static_cast<int>(card.kind);
    case Present: return QFileInfo(card.path).isFile();
    case CardX: return card.position.x();
    case CardY: return card.position.y();
    case Width: return card.size.width();
    case Height: return card.size.height();
    case CardText: return card.text;
    case Depth: return card.depth;
    default: return {};
    }
}

std::optional<QString> Board::load()
{
    const QString path = directory_ + "/board.json";
    QFile file(path);
    if (!file.exists() && !QFileInfo(path).isSymLink())
        return std::nullopt;
    if (!file.open(QIODevice::ReadOnly))
        return tr("Cannot read board.json: %1").arg(file.errorString());
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return tr("Cannot read board.json: %1").arg(file.errorString());
    const auto document = QJsonDocument::fromJson(bytes);
    const auto root = document.object();
    const auto version = root.value("version");
    if (version.isDouble() && version.toDouble() > 2)
        return tr("This board needs a newer app version.");

    const auto viewport = root.value("viewport").toObject();
    const QPointF offset(number(viewport, "x"), number(viewport, "y"));
    const double scale = number(viewport, "scale");
    QList<Card> loaded;
    bool valid = (version.toDouble() == 1 || version.toDouble() == 2) && validPoint(offset)
        && scale >= minScale && scale <= maxScale && root.value("cards").isArray();
    for (const auto &entry : root.value("cards").toArray()) {
        const auto object = entry.toObject();
        const QString source = object.value("path").toString();
        const int kind = object.value("kind").toInt(-1);
        const int depth = object.value("z").toInt(-1);
        const QPointF position(number(object, "x"), number(object, "y"));
        const QSizeF size(number(object, "width"), number(object, "height"));
        if (!QDir::isAbsolutePath(source) || kind < 0 || kind > static_cast<int>(MediaKind::Text) || depth < 0
            || !validPoint(position) || !validSize(size)) {
            valid = false;
            break;
        }
        loaded.append({source, static_cast<MediaKind>(kind), position, size, depth});
    }
    if (!valid) {
        const QString backupPath = path + ".corrupt-" + uuid();
        if (!file.copy(backupPath))
            return tr("Cannot back up damaged board.json: %1").arg(file.errorString());
        setStatus(tr("Damaged board backed up as %1.").arg(QFileInfo(backupPath).fileName()));
        return std::nullopt;
    }

    cards_ = std::move(loaded);
    offset_ = offset;
    scale_ = scale;
    for (const auto &card : cards_)
        depth_ = std::max(depth_, card.depth);
    return std::nullopt;
}

void Board::save()
{
    QJsonArray cards;
    for (const auto &card : cards_) {
        cards.append(QJsonObject{{"path", card.path}, {"kind", static_cast<int>(card.kind)},
                                 {"x", card.position.x()}, {"y", card.position.y()},
                                 {"width", card.size.width()}, {"height", card.size.height()},
                                 {"z", card.depth}});
    }
    const QByteArray bytes = QJsonDocument(QJsonObject{
        {"version", 2}, {"cards", cards},
        {"viewport", QJsonObject{{"x", offset_.x()}, {"y", offset_.y()}, {"scale", scale_}}}
    }).toJson();
    QSaveFile file(directory_ + "/board.json");
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        setStatus(tr("Could not save board.json. Changes are in memory."));
}

void Board::setStatus(const QString &message)
{
    status_ = message;
    emit statusChanged();
}

int Board::nextDepth()
{
    if (depth_ == std::numeric_limits<int>::max()) {
        QList<int> order;
        for (int row = 0; row < cards_.size(); ++row)
            order.append(row);
        std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
            return cards_[a].depth < cards_[b].depth;
        });
        depth_ = 0;
        for (int row : order)
            cards_[row].depth = ++depth_;
        emit dataChanged(index(0), index(cards_.size() - 1), {Depth});
    }
    return ++depth_;
}

void Board::append(Card card)
{
    card.depth = nextDepth();
    const int row = cards_.size();
    beginInsertRows({}, row, row);
    cards_.append(std::move(card));
    endInsertRows();
    selected_ = row;
    emit selectionChanged();
}

void Board::importFiles(const QList<QUrl> &urls, QPointF screenPosition)
{
    if (!validPoint(screenPosition))
        return;
    QPointF position = (screenPosition - offset_) / scale_;
    const auto count = cards_.size();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile() || !url.host().isEmpty())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (!file.isAbsolute() || !file.isFile())
            continue;
        const QString path = QDir::cleanPath(file.absoluteFilePath());
        if (isTextFile(path)) {
            if (!appendText(path, position))
                continue;
        } else {
            append(inspectFile(path, position, 0));
        }
        position += QPointF(24, 24);
    }
    if (cards_.size() != count) {
        refreshWatches();
        save();
    }
}

void Board::paste(QPointF screenPosition)
{
    if (!validPoint(screenPosition))
        return;
    QClipboard *clipboard = QGuiApplication::clipboard();
    const QMimeData *data = clipboard->mimeData();
    if (data && data->hasImage()) {
        const QImage image = clipboard->image();
        if (!image.isNull()) {
            pasteImage(image, screenPosition);
            return;
        }
    }
    if (data && data->hasUrls()) {
        const auto count = cards_.size();
        importFiles(data->urls(), screenPosition);
        if (cards_.size() != count)
            return;
    }
    QString text = data ? data->text() : QString();
    if (text.isEmpty() && data && data->hasFormat("text/plain;charset=utf-8"))
        text = QString::fromUtf8(data->data("text/plain;charset=utf-8"));
    if (text.isEmpty())
        text = clipboard->text();
    if (text.trimmed().isEmpty())
        return;
    const QString path = writeNote(text);
    if (!path.isEmpty())
        importFiles({QUrl::fromLocalFile(path)}, screenPosition);
}

void Board::pasteImage(const QImage &image, QPointF screenPosition)
{
    const QString assets = directory_ + "/assets";
    if (!QDir().mkpath(assets)) {
        setStatus(tr("Could not create the clipboard asset directory."));
        return;
    }
    const QString path = assets + "/" + uuid() + ".png";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
        setStatus(tr("Could not save the clipboard image."));
        return;
    }
    append(inspectFile(path, (screenPosition - offset_) / scale_, 0));
    save();
}

void Board::select(int row)
{
    if (row != -1 && !has(row))
        return;
    selected_ = row;
    emit selectionChanged();
    if (has(row) && cards_[row].depth != depth_) {
        const int depth = nextDepth();
        cards_[row].depth = depth;
        emit dataChanged(index(row), index(row), {Depth});
        save();
    }
}

void Board::removeSelected()
{
    if (!has(selected_) || !removeCardAndOwnedNote(selected_))
        return;
    refreshWatches();
    save();
}

int Board::removePaths(const QStringList &paths)
{
    QSet<QString> targets;
    for (const auto &path : paths)
        targets.insert(QFileInfo(path).absoluteFilePath());

    int removed = 0;
    for (int row = cards_.size() - 1; row >= 0; --row) {
        if (targets.contains(cards_[row].path) && removeCardAndOwnedNote(row))
            ++removed;
    }
    if (removed > 0) {
        refreshWatches();
        save();
    }
    return removed;
}

bool Board::removeCardAndOwnedNote(int row)
{
    const auto &card = cards_[row];
    if (card.kind == MediaKind::Text && ownsNote(card.path)
        && QFileInfo::exists(card.path) && !QFile::remove(card.path)) {
        setStatus(tr("Could not remove the note file."));
        return false;
    }
    removeCard(row);
    return true;
}

void Board::removeCard(int row)
{
    beginRemoveRows({}, row, row);
    cards_.removeAt(row);
    endRemoveRows();
    if (selected_ >= row) {
        selected_ = selected_ == row ? -1 : selected_ - 1;
        emit selectionChanged();
    }
}

void Board::move(int row, QPointF position)
{
    if (!has(row) || !validPoint(position))
        return;
    cards_[row].position = position;
    emit dataChanged(index(row), index(row), {CardX, CardY});
    save();
}

void Board::resize(int row, QSizeF size, QPointF position)
{
    if (!has(row) || !validSize(size) || !validPoint(position))
        return;
    cards_[row].size = size;
    cards_[row].position = position;
    emit dataChanged(index(row), index(row), {Width, Height, CardX, CardY});
    save();
}

void Board::pan(QPointF offset)
{
    if (!validPoint(offset))
        return;
    offset_ = offset;
    emit viewportChanged();
    save();
}

void Board::zoom(QPointF pointer, double factor)
{
    zoomTo(pointer, scale_ * factor);
}

void Board::zoomTo(QPointF pointer, double scale)
{
    if (!validPoint(pointer) || !std::isfinite(scale) || scale <= 0)
        return;
    const double next = std::clamp(scale, minScale, maxScale);
    offset_ = zoomOffset(offset_, pointer, scale_, next);
    scale_ = next;
    emit viewportChanged();
    save();
}

void Board::open(int row)
{
    if (!has(row) || !QFileInfo(cards_[row].path).isFile())
        return;
    if (cards_[row].kind == MediaKind::Text) {
        auto command = textEditorCommand(textEditor_, cards_[row].path);
        if (command.isEmpty())
            setStatus(tr("The text editor command is empty."));
        else if (const QString program = command.takeFirst(); !QProcess::startDetached(program, command))
            setStatus(tr("Could not start the text editor."));
    } else if (cards_[row].kind == MediaKind::File
             && !QProcess::startDetached("xdg-open", {cards_[row].path}))
        setStatus(tr("Could not start xdg-open."));
}

void Board::editSelectedText()
{
    if (has(selected_) && cards_[selected_].kind == MediaKind::Text)
        open(selected_);
}

QString Board::notesDirectory() const
{
    return directory_ + "/notes";
}

bool Board::ownsNote(const QString &path) const
{
    return QFileInfo(path).absolutePath() == notesDirectory()
        && !QFileInfo(notesDirectory()).isSymLink();
}

bool Board::appendText(const QString &path, QPointF position)
{
    if (ownsNote(path) && std::any_of(cards_.cbegin(), cards_.cend(), [&](const Card &card) {
            return card.path == path;
        }))
        return false;
    const auto content = readText(path);
    if (!content || content->trimmed().isEmpty())
        return false;
    Card card = inspectFile(path, position, 0);
    card.text = *content;
    append(std::move(card));
    return true;
}

void Board::refreshWatches()
{
    QSet<QString> files;
    QSet<QString> directories{directory_, notesDirectory()};
    for (const auto &card : cards_) {
        if (card.kind == MediaKind::Text) {
            files.insert(card.path);
            directories.insert(QFileInfo(card.path).absolutePath());
        }
    }

    const auto update = [this](const QSet<QString> &wanted, const QStringList &current) {
        const QSet<QString> watched(current.cbegin(), current.cend());
        const auto add = wanted - watched;
        const auto remove = watched - wanted;
        for (const auto &path : remove)
            watcher_.removePath(path);
        for (const auto &path : add) {
            if (QFileInfo::exists(path))
                watcher_.addPath(path);
        }
    };
    update(files, watcher_.files());
    update(directories, watcher_.directories());
}

void Board::refreshTextCards()
{
    refreshWatches();
    bool changed = false;
    for (int row = cards_.size() - 1; row >= 0; --row) {
        auto &card = cards_[row];
        if (card.kind != MediaKind::Text)
            continue;
        const auto content = readText(card.path);
        if (!content)
            continue;
        if (content->trimmed().isEmpty()) {
            if (ownsNote(card.path) && QFileInfo::exists(card.path) && !QFile::remove(card.path))
                setStatus(tr("Could not remove the empty note file."));
            removeCard(row);
            changed = true;
        } else if (card.text != *content) {
            card.text = *content;
            emit dataChanged(index(row), index(row), {CardText, Present});
        }
    }

    if (!QFileInfo(notesDirectory()).isSymLink()) {
        const QDir notes(notesDirectory());
        QPointF position = (QPointF(48, 48) - offset_) / scale_;
        for (const auto &entry : notes.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            if (entry.suffix().compare("md", Qt::CaseInsensitive) == 0
                && appendText(entry.absoluteFilePath(), position)) {
                changed = true;
                position += QPointF(24, 24);
            }
        }
    }
    if (changed) {
        refreshWatches();
        save();
    }
}

QString Board::writeNote(const QString &text)
{
    const QString path = notesDirectory() + "/" + uuid() + ".md";
    QSaveFile file(path);
    const QByteArray bytes = text.toUtf8();
    if (!ownsNote(path) || !QDir().mkpath(notesDirectory()) || !file.open(QIODevice::WriteOnly)
        || file.write(bytes) != bytes.size() || !file.commit()) {
        setStatus(tr("Could not save the note."));
        return {};
    }
    return path;
}
