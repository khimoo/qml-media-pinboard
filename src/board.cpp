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
enum Role { Source = Qt::UserRole, Name, Kind, Present, CardX, CardY, Width, Height, Depth };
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

QString uuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
}

Card inspectFile(const QString &path, QPointF position, int depth)
{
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

Board::Board(QString directory, QObject *parent)
    : QAbstractListModel(parent), directory_(std::move(directory))
{
    if (!QDir().mkpath(directory_)) {
        setStatus(tr("Cannot create the state directory. Board is read-only."));
        return;
    }
    lock_ = std::make_unique<QLockFile>(directory_ + "/board.lock");
    lock_->setStaleLockTime(0);
    writable_ = lock_->tryLock();
    load();
    if (!writable_ && status_.isEmpty())
        setStatus(tr("State is locked or unavailable. Board is read-only."));
}

int Board::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : cards_.size();
}

QHash<int, QByteArray> Board::roleNames() const
{
    return {{Source, "sourceUrl"}, {Name, "fileName"}, {Kind, "mediaKind"},
            {Present, "present"}, {CardX, "cardX"}, {CardY, "cardY"},
            {Width, "cardWidth"}, {Height, "cardHeight"}, {Depth, "depth"}};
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
    case Depth: return card.depth;
    default: return {};
    }
}

void Board::load()
{
    const QString path = directory_ + "/board.json";
    QFile file(path);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly)) {
        writable_ = false;
        setStatus(tr("Cannot read board.json. Board is read-only."));
        return;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        writable_ = false;
        setStatus(tr("Cannot read board.json. Board is read-only."));
        return;
    }
    const auto document = QJsonDocument::fromJson(bytes);
    const auto root = document.object();
    const auto version = root.value("version");
    if (version.isDouble() && version.toDouble() > 1) {
        writable_ = false;
        setStatus(tr("This board needs a newer app version. Board is read-only."));
        return;
    }

    const auto viewport = root.value("viewport").toObject();
    const QPointF offset(number(viewport, "x"), number(viewport, "y"));
    const double scale = number(viewport, "scale");
    QList<Card> loaded;
    bool valid = version.toDouble() == 1 && validPoint(offset)
        && scale >= minScale && scale <= maxScale && root.value("cards").isArray();
    for (const auto &entry : root.value("cards").toArray()) {
        const auto object = entry.toObject();
        const QString source = object.value("path").toString();
        const int kind = object.value("kind").toInt(-1);
        const int depth = object.value("z").toInt(-1);
        const QPointF position(number(object, "x"), number(object, "y"));
        const QSizeF size(number(object, "width"), number(object, "height"));
        if (!QDir::isAbsolutePath(source) || kind < 0 || kind > 3 || depth < 0
            || !validPoint(position) || !validSize(size)) {
            valid = false;
            break;
        }
        loaded.append({source, static_cast<MediaKind>(kind), position, size, depth});
    }
    if (!valid) {
        const QString backupPath = path + ".corrupt-" + uuid();
        if (writable_ && file.copy(backupPath)) {
            setStatus(tr("Damaged board backed up as %1.").arg(QFileInfo(backupPath).fileName()));
        } else {
            writable_ = false;
            setStatus(tr("Cannot back up damaged board.json. Board is read-only."));
        }
        return;
    }

    cards_ = std::move(loaded);
    offset_ = offset;
    scale_ = scale;
    for (const auto &card : cards_)
        depth_ = std::max(depth_, card.depth);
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
        {"version", 1}, {"cards", cards},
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
    if (!writable_ || !validPoint(screenPosition))
        return;
    QPointF position = (screenPosition - offset_) / scale_;
    const auto count = cards_.size();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile() || !url.host().isEmpty())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (!file.isAbsolute() || !file.isFile())
            continue;
        append(inspectFile(file.absoluteFilePath(), position, 0));
        position += QPointF(24, 24);
    }
    if (cards_.size() != count)
        save();
}

void Board::paste(QPointF screenPosition)
{
    if (!writable_ || !validPoint(screenPosition))
        return;
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    if (!data)
        return;
    if (data->hasUrls()) {
        importFiles(data->urls(), screenPosition);
        return;
    }
    if (!data->hasImage())
        return;
    const QImage image = QGuiApplication::clipboard()->image();
    if (image.isNull())
        return;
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
    if (writable_ && has(row) && cards_[row].depth != depth_) {
        const int depth = nextDepth();
        cards_[row].depth = depth;
        emit dataChanged(index(row), index(row), {Depth});
        save();
    }
}

void Board::removeSelected()
{
    if (!writable_ || !has(selected_))
        return;
    const int row = selected_;
    beginRemoveRows({}, row, row);
    cards_.removeAt(row);
    endRemoveRows();
    select(-1);
    save();
}

void Board::move(int row, QPointF position)
{
    if (!writable_ || !has(row) || !validPoint(position))
        return;
    cards_[row].position = position;
    emit dataChanged(index(row), index(row), {CardX, CardY});
    save();
}

void Board::resize(int row, QSizeF size, QPointF position)
{
    if (!writable_ || !has(row) || !validSize(size) || !validPoint(position))
        return;
    cards_[row].size = size;
    cards_[row].position = position;
    emit dataChanged(index(row), index(row), {Width, Height, CardX, CardY});
    save();
}

void Board::pan(QPointF offset)
{
    if (!writable_ || !validPoint(offset))
        return;
    offset_ = offset;
    emit viewportChanged();
    save();
}

void Board::zoom(QPointF pointer, double factor)
{
    if (!writable_ || !validPoint(pointer) || !std::isfinite(factor) || factor <= 0)
        return;
    const double next = std::clamp(scale_ * factor, minScale, maxScale);
    offset_ = zoomOffset(offset_, pointer, scale_, next);
    scale_ = next;
    emit viewportChanged();
    save();
}

void Board::open(int row)
{
    if (has(row) && cards_[row].kind == MediaKind::File && QFileInfo(cards_[row].path).isFile()
        && !QProcess::startDetached("xdg-open", {cards_[row].path}))
        setStatus(tr("Could not start xdg-open."));
}
