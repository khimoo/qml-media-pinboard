#include "video.h"

#include <QPainter>
#include <QVideoFrame>
#include <QtQml/qqml.h>

namespace {
void paintFrame(QPainter *painter, const QSizeF &bounds, const QImage &image)
{
    if (image.isNull())
        return;
    const QSizeF size = QSizeF(image.size()).scaled(bounds, Qt::KeepAspectRatio);
    const QPointF origin((bounds.width() - size.width()) / 2,
                         (bounds.height() - size.height()) / 2);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(QRectF(origin, size), image);
}
}

VideoItem::VideoItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    audio_.setMuted(true);
    player_.setAudioOutput(&audio_);
    player_.setVideoSink(&sink_);
    player_.setLoops(QMediaPlayer::Infinite);
    connect(&sink_, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame &frame) {
        if (frame.isValid()) {
            image_ = frame.toImage();
            update();
        }
    });
    connect(&player_, &QMediaPlayer::playingChanged, this, &VideoItem::playingChanged);
    connect(&audio_, &QAudioOutput::mutedChanged, this, &VideoItem::mutedChanged);
    connect(&player_, &QMediaPlayer::errorChanged, this, &VideoItem::errorChanged);
}

void VideoItem::setSource(const QUrl &source)
{
    if (source == player_.source())
        return;
    audio_.setMuted(true);
    image_ = {};
    update();
    player_.setSource(source);
    emit sourceChanged();
    if (!source.isEmpty())
        player_.play();
}

void VideoItem::togglePlayback()
{
    if (playing())
        player_.pause();
    else
        player_.play();
}

void VideoItem::paint(QPainter *painter)
{
    paintFrame(painter, {width(), height()}, image_);
}

AnimationItem::AnimationItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    connect(&movie_, &QMovie::frameChanged, this, [this](int frame) {
        multipleFrames_ |= frame > 0;
        image_ = movie_.currentImage();
        update();
    });
    connect(&movie_, &QMovie::error, this, [this] {
        failed_ = true;
        emit failedChanged();
    });
    connect(&movie_, &QMovie::finished, this, [this] {
        if (!failed_ && multipleFrames_) {
            movie_.stop();
            movie_.start();
        }
    }, Qt::QueuedConnection);
}

void AnimationItem::setSource(const QUrl &source)
{
    if (source == this->source())
        return;
    movie_.stop();
    image_ = {};
    update();
    failed_ = false;
    multipleFrames_ = false;
    emit failedChanged();
    movie_.setFileName(source.toLocalFile());
    emit sourceChanged();
    if (!source.isEmpty())
        movie_.start();
}

void AnimationItem::paint(QPainter *painter)
{
    paintFrame(painter, {width(), height()}, image_);
}

void registerMediaItems()
{
    qmlRegisterType<VideoItem>("Pinboard", 1, 0, "BoardVideo");
    qmlRegisterType<AnimationItem>("Pinboard", 1, 0, "BoardAnimation");
}
