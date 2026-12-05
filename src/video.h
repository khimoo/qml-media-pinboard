#pragma once

#include <QAudioOutput>
#include <QImage>
#include <QMediaPlayer>
#include <QMovie>
#include <QQuickPaintedItem>
#include <QVideoSink>

class VideoItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit VideoItem(QQuickItem *parent = nullptr);
    QUrl source() const { return player_.source(); }
    void setSource(const QUrl &source);
    bool playing() const { return player_.isPlaying(); }
    bool muted() const { return audio_.isMuted(); }
    void setMuted(bool muted) { audio_.setMuted(muted); }
    QString error() const { return player_.errorString(); }
    Q_INVOKABLE void togglePlayback();
    void paint(QPainter *painter) override;

signals:
    void sourceChanged();
    void playingChanged();
    void mutedChanged();
    void errorChanged();

private:
    QAudioOutput audio_;
    QVideoSink sink_;
    QMediaPlayer player_;
    QImage image_;
};

class AnimationItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY failedChanged)

public:
    explicit AnimationItem(QQuickItem *parent = nullptr);
    QUrl source() const { return QUrl::fromLocalFile(movie_.fileName()); }
    void setSource(const QUrl &source);
    bool failed() const { return failed_; }
    void paint(QPainter *painter) override;

signals:
    void sourceChanged();
    void failedChanged();

private:
    QMovie movie_;
    QImage image_;
    bool failed_ = false;
    bool multipleFrames_ = false;
};

void registerMediaItems();
