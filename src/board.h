#pragma once

#include <QAbstractListModel>
#include <QImage>
#include <QLockFile>
#include <QPointF>
#include <QSizeF>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <memory>

enum class MediaKind { File, Image, Animation, Video };

struct Card {
    QString path;
    MediaKind kind;
    QPointF position;
    QSizeF size;
    int depth;
};

Card inspectFile(const QString &path, QPointF position, int depth);
QPointF zoomOffset(QPointF offset, QPointF pointer, double oldScale, double newScale);

class Board final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QPointF offset READ offset NOTIFY viewportChanged)
    Q_PROPERTY(double scale READ scale NOTIFY viewportChanged)
    Q_PROPERTY(int selected READ selected NOTIFY selectionChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    explicit Board(QString directory, QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QPointF offset() const { return offset_; }
    double scale() const { return scale_; }
    int selected() const { return selected_; }
    QString status() const { return status_; }

    Q_INVOKABLE void importFiles(const QList<QUrl> &urls, QPointF screenPosition);
    Q_INVOKABLE void paste(QPointF screenPosition);
    Q_INVOKABLE void select(int row);
    Q_INVOKABLE void removeSelected();
    Q_INVOKABLE void move(int row, QPointF position);
    Q_INVOKABLE void resize(int row, QSizeF size, QPointF position);
    Q_INVOKABLE void pan(QPointF offset);
    Q_INVOKABLE void zoom(QPointF pointer, double factor);
    Q_INVOKABLE void open(int row);

signals:
    void viewportChanged();
    void selectionChanged();
    void statusChanged();

private:
    void load();
    void save();
    void setStatus(const QString &message);
    void append(Card card);
    int nextDepth();
    bool has(int row) const { return row >= 0 && row < cards_.size(); }

    QString directory_;
    std::unique_ptr<QLockFile> lock_;
    QList<Card> cards_;
    QPointF offset_;
    double scale_ = 1;
    int selected_ = -1;
    int depth_ = 0;
    bool writable_ = false;
    QString status_;
};
