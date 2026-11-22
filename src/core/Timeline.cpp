#include "Timeline.h"

#include <QtGlobal>

namespace VideoEditor {

namespace {

int clampSpeed(int speedMilli)
{
    return qBound(kMinSpeedMilli, speedMilli, kMaxSpeedMilli);
}

} // namespace

QString trackTypeToString(TrackType type)
{
    switch (type) {
    case TrackType::Video:
        return QStringLiteral("video");
    case TrackType::Audio:
        return QStringLiteral("audio");
    case TrackType::Subtitle:
        return QStringLiteral("subtitle");
    }
    return QStringLiteral("video");
}

TrackType trackTypeFromString(const QString &text, bool *ok)
{
    const QString value = text.trimmed().toLower();
    if (ok)
        *ok = true;
    if (value == QStringLiteral("video"))
        return TrackType::Video;
    if (value == QStringLiteral("audio"))
        return TrackType::Audio;
    if (value == QStringLiteral("subtitle"))
        return TrackType::Subtitle;
    if (ok)
        *ok = false;
    return TrackType::Video;
}

QList<SubtitleStyle> builtinSubtitleStyles()
{
    SubtitleStyle boxed;
    boxed.id = QStringLiteral("boxed");
    boxed.name = QStringLiteral("黑底白字");
    boxed.backgroundArgb = 0xB0000000;
    boxed.outlineWidth = 1;

    SubtitleStyle bold;
    bold.id = QStringLiteral("bold-outline");
    bold.name = QStringLiteral("粗描边");
    bold.fontPixelSize = 56;
    bold.outlineWidth = 4;

    return {SubtitleStyle{}, boxed, bold};
}

QList<int> displayTrackOrder(const QList<Track> &tracks)
{
    QList<int> video;
    QList<int> audio;
    QList<int> subtitle;
    for (int i = 0; i < tracks.size(); ++i) {
        switch (tracks.at(i).type) {
        case TrackType::Video:
            video.prepend(i); // highest composited layer on top
            break;
        case TrackType::Audio:
            audio.append(i);
            break;
        case TrackType::Subtitle:
            subtitle.append(i);
            break;
        }
    }
    QList<int> order;
    order.reserve(tracks.size());
    order.append(video);
    order.append(audio);
    order.append(subtitle);
    return order;
}

int64_t scaleBySpeed(int64_t timelineDeltaUs, int speedMilli)
{
    if (timelineDeltaUs <= 0)
        return 0;
    return (timelineDeltaUs * clampSpeed(speedMilli) + 500) / 1000;
}

int64_t unscaleBySpeed(int64_t sourceDeltaUs, int speedMilli)
{
    if (sourceDeltaUs <= 0)
        return 0;
    const int speed = clampSpeed(speedMilli);
    return (sourceDeltaUs * 1000 + speed / 2) / speed;
}

int64_t Clip::timelineDurationUs() const
{
    return unscaleBySpeed(sourceOutUs - sourceInUs, speedMilli);
}

int64_t sourceTimeAt(const Clip &clip, int64_t timelineUs)
{
    const int64_t deltaUs = qMax<int64_t>(0, timelineUs - clip.timelineStartUs);
    const int64_t sourceUs = clip.sourceInUs + scaleBySpeed(deltaUs, clip.speedMilli);
    return qBound(clip.sourceInUs, sourceUs, clip.sourceOutUs);
}

int keyframeVolumeMilliAt(const Clip &clip, int64_t localTimeUs)
{
    const QList<VolumeKeyframe> &keyframes = clip.audio.keyframes;
    if (keyframes.isEmpty())
        return 1000;
    if (localTimeUs <= keyframes.first().timeUs)
        return keyframes.first().volumeMilli;
    for (int i = 1; i < keyframes.size(); ++i) {
        const VolumeKeyframe &a = keyframes.at(i - 1);
        const VolumeKeyframe &b = keyframes.at(i);
        if (localTimeUs > b.timeUs)
            continue;
        const int64_t span = b.timeUs - a.timeUs;
        if (span <= 0)
            continue;
        const int64_t numerator =
            int64_t(b.volumeMilli - a.volumeMilli) * (localTimeUs - a.timeUs);
        const int64_t delta = numerator >= 0
            ? (numerator + span / 2) / span
            : -((-numerator + span / 2) / span);
        return qBound(0, int(a.volumeMilli + delta), 2000);
    }
    return keyframes.last().volumeMilli;
}

} // namespace VideoEditor
