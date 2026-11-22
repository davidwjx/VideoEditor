#include <gtest/gtest.h>

#include <QTemporaryDir>

#include "ProjectDocument.h"
#include "ProjectSerializer.h"
#include "TimelineEditor.h"

using namespace VideoEditor;

namespace {

Asset makeAsset(const QString &id, const QString &path)
{
    MediaInfo info;
    info.path = path;
    info.container = QStringLiteral("MP4");
    info.videoCodec = QStringLiteral("h264");
    info.audioCodec = QStringLiteral("aac");
    info.width = 640;
    info.height = 360;
    info.frameRate = Rational{30, 1};
    info.durationUs = 8'000'000;
    info.hasAudio = true;
    info.hasVideo = true;
    info.kind = MediaKind::Video;
    info.supported = true;
    return Asset{id, path, info, {}};
}

Clip makeClip(const QString &id, const QString &assetId, const QString &linkId,
              int64_t inUs, int64_t outUs, int speedMilli)
{
    Clip clip;
    clip.id = id;
    clip.assetId = assetId;
    clip.linkId = linkId;
    clip.sourceInUs = inUs;
    clip.sourceOutUs = outUs;
    clip.timelineStartUs = 0;
    clip.speedMilli = speedMilli;
    clip.preservePitch = true;
    clip.transform.scaleMilli = 1250;
    clip.audio.volumeMilli = 800;
    clip.audio.panMilli = -250;
    return clip;
}

struct Fixture {
    Fixture()
    {
        document.setProject(Project{});
        document.addAsset(makeAsset(QStringLiteral("asset-v"),
                                    QStringLiteral("C:/media/v.mp4")));
        document.addAsset(makeAsset(QStringLiteral("asset-a"),
                                    QStringLiteral("C:/media/a.m4a")));
    }

    ProjectDocument document;

    const Track &videoTrack() const { return document.project().tracks.at(0); }
    const Track &audioTrack() const { return document.project().tracks.at(1); }
};

void addPair(Fixture &fixture, int speedMilli = 1000,
             int64_t videoOutUs = 8'000'000, int64_t audioOutUs = 8'000'000)
{
    TimelineEditor editor(fixture.document);
    editor.addClip(QStringLiteral("track-v1"),
                   makeClip(QStringLiteral("clip-v"), QStringLiteral("asset-v"),
                            QStringLiteral("link-1"), 0, videoOutUs, speedMilli));
    editor.addClip(QStringLiteral("track-a1"),
                   makeClip(QStringLiteral("clip-a"), QStringLiteral("asset-a"),
                            QStringLiteral("link-1"), 0, audioOutUs, speedMilli));
}

QList<SpeedSegment> defaultSegments()
{
    return {{0, 4'000'000, 2000}, {4'000'000, 8'000'000, 500}};
}

SmartSpeedTarget targetFor(TimelineEditor &editor)
{
    QString error;
    const auto target = editor.smartSpeedTarget(
        QStringLiteral("track-v1"), QStringLiteral("clip-v"), &error);
    if (!target)
        ADD_FAILURE() << error.toStdString();
    return target.value_or(SmartSpeedTarget{});
}

void expectRejectedWithoutChange(TimelineEditor &editor, ProjectDocument &document,
                                 const SmartSpeedTarget &target,
                                 const QList<SpeedSegment> &segments)
{
    const Project before = document.project();
    const int undoIndex = document.undoStack()->index();
    QString error;
    EXPECT_FALSE(editor.applySmartSpeed(target, segments, &error));
    EXPECT_FALSE(error.isEmpty());
    EXPECT_EQ(document.project(), before);
    EXPECT_EQ(document.undoStack()->index(), undoIndex);
}

void setPairAudio(Fixture &fixture, const AudioParams &params)
{
    TimelineEditor editor(fixture.document);
    editor.setClipAudio(QStringLiteral("track-v1"), QStringLiteral("clip-v"), params);
    editor.setClipAudio(QStringLiteral("track-a1"), QStringLiteral("clip-a"), params);
}

} // namespace

TEST(SmartSpeedEditor, ReplacesAlignedPairWithContiguousIndependentSegments)
{
    Fixture fixture;
    addPair(fixture);
    TimelineEditor editor(fixture.document);
    const SmartSpeedTarget target = targetFor(editor);
    const Project before = fixture.document.project();
    const int undoBefore = fixture.document.undoStack()->index();

    QString error;
    ASSERT_TRUE(editor.applySmartSpeed(target, defaultSegments(), &error))
        << error.toStdString();
    EXPECT_EQ(fixture.document.undoStack()->index(), undoBefore + 1);
    ASSERT_EQ(fixture.videoTrack().clips.size(), 2);
    ASSERT_EQ(fixture.audioTrack().clips.size(), 2);
    for (const Track *track : {&fixture.videoTrack(), &fixture.audioTrack()}) {
        const Clip &fast = track->clips.at(0);
        const Clip &slow = track->clips.at(1);
        EXPECT_EQ(fast.timelineStartUs, 0);
        EXPECT_EQ(fast.timelineEndUs(), 2'000'000);
        EXPECT_EQ(slow.timelineStartUs, 2'000'000);
        EXPECT_EQ(slow.timelineEndUs(), 10'000'000);
        EXPECT_EQ(fast.sourceInUs, 0);
        EXPECT_EQ(fast.sourceOutUs, 4'000'000);
        EXPECT_EQ(slow.sourceInUs, 4'000'000);
        EXPECT_EQ(slow.sourceOutUs, 8'000'000);
        EXPECT_EQ(fast.speedMilli, 2000);
        EXPECT_EQ(slow.speedMilli, 500);
        EXPECT_FALSE(fast.preservePitch);
        EXPECT_FALSE(slow.preservePitch);
        EXPECT_EQ(fast.transform.scaleMilli, 1250);
        EXPECT_EQ(fast.audio.volumeMilli, 800);
        EXPECT_EQ(slow.audio.panMilli, -250);
        EXPECT_EQ(fast.linkId, QStringLiteral("link-1"));
        EXPECT_NE(slow.linkId, QStringLiteral("link-1"));
        EXPECT_FALSE(slow.linkId.isEmpty());
    }
    EXPECT_EQ(fixture.videoTrack().clips.at(0).id, QStringLiteral("clip-v"));
    EXPECT_EQ(fixture.audioTrack().clips.at(0).id, QStringLiteral("clip-a"));
    EXPECT_NE(fixture.videoTrack().clips.at(1).id, QStringLiteral("clip-v"));
    EXPECT_NE(fixture.audioTrack().clips.at(1).id, QStringLiteral("clip-a"));
    EXPECT_EQ(fixture.videoTrack().clips.at(1).linkId,
              fixture.audioTrack().clips.at(1).linkId);

    const Project after = fixture.document.project();
    fixture.document.undo();
    EXPECT_EQ(fixture.document.project(), before);
    fixture.document.redo();
    EXPECT_EQ(fixture.document.project(), after);

    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("smart.veproj"));
    ASSERT_TRUE(ProjectSerializer::save(fixture.document.project(), path, &error))
        << error.toStdString();
    const auto loaded = ProjectSerializer::load(path, &error);
    ASSERT_TRUE(loaded.has_value()) << error.toStdString();
    EXPECT_EQ(*loaded, after);
}

TEST(SmartSpeedEditor, RemapsVolumeKeyframesAndKeepsOnlyOuterFades)
{
    Fixture fixture;
    addPair(fixture);
    AudioParams params;
    params.volumeMilli = 800;
    params.panMilli = -250;
    params.fadeInUs = 500'000;
    params.fadeOutUs = 750'000;
    params.keyframes = {{0, 1000}, {4'000'000, 2000}, {8'000'000, 1000}};
    setPairAudio(fixture, params);
    TimelineEditor editor(fixture.document);
    const SmartSpeedTarget target = targetFor(editor);

    QString error;
    ASSERT_TRUE(editor.applySmartSpeed(target, defaultSegments(), &error))
        << error.toStdString();
    ASSERT_EQ(fixture.audioTrack().clips.size(), 2);
    const Clip &fast = fixture.audioTrack().clips.at(0);
    const Clip &slow = fixture.audioTrack().clips.at(1);
    EXPECT_EQ(fast.audio.keyframes,
              (QList<VolumeKeyframe>{{0, 1000}, {2'000'000, 2000}}));
    EXPECT_EQ(slow.audio.keyframes,
              (QList<VolumeKeyframe>{{0, 2000}, {8'000'000, 1000}}));
    EXPECT_EQ(fast.audio.fadeInUs, 500'000);
    EXPECT_EQ(fast.audio.fadeOutUs, 0);
    EXPECT_EQ(slow.audio.fadeInUs, 0);
    EXPECT_EQ(slow.audio.fadeOutUs, 750'000);
    EXPECT_EQ(fast.audio.volumeMilli, 800);
    EXPECT_EQ(slow.audio.panMilli, -250);
}

TEST(SmartSpeedEditor, ExistingSpeedMapsKeyframesBySourceAndIsNotMultiplied)
{
    Fixture fixture;
    addPair(fixture, 2000);
    AudioParams params;
    params.keyframes = {{0, 1000}, {2'000'000, 2000}, {4'000'000, 1000}};
    setPairAudio(fixture, params);
    TimelineEditor editor(fixture.document);
    const SmartSpeedTarget target = targetFor(editor);

    QString error;
    ASSERT_TRUE(editor.applySmartSpeed(target, defaultSegments(), &error))
        << error.toStdString();
    ASSERT_EQ(fixture.audioTrack().clips.size(), 2);
    EXPECT_EQ(fixture.audioTrack().clips.at(0).speedMilli, 2000);
    EXPECT_EQ(fixture.audioTrack().clips.at(0).timelineEndUs(), 2'000'000);
    EXPECT_EQ(fixture.audioTrack().clips.at(0).audio.keyframes,
              (QList<VolumeKeyframe>{{0, 1000}, {2'000'000, 2000}}));
    EXPECT_EQ(fixture.audioTrack().clips.at(1).audio.keyframes,
              (QList<VolumeKeyframe>{{0, 2000}, {8'000'000, 1000}}));
}

TEST(SmartSpeedEditor, DoesNotMoveUnrelatedClipsOrSubtitles)
{
    Fixture fixture;
    addPair(fixture);
    TimelineEditor editor(fixture.document);
    Clip unrelated = makeClip(QStringLiteral("other"), QStringLiteral("asset-v"),
                              QString(), 0, 1'000'000, 1000);
    unrelated.timelineStartUs = 20'000'000;
    editor.addClip(QStringLiteral("track-v1"), unrelated);
    SubtitleCue cue;
    cue.id = QStringLiteral("cue-1");
    cue.startUs = 1'000'000;
    cue.endUs = 3'000'000;
    cue.text = QStringLiteral("保留字幕");
    editor.addSubtitleCue(QStringLiteral("track-s1"), cue);
    const SmartSpeedTarget target = targetFor(editor);

    QString error;
    ASSERT_TRUE(editor.applySmartSpeed(target, defaultSegments(), &error))
        << error.toStdString();
    ASSERT_EQ(fixture.videoTrack().clips.size(), 3);
    EXPECT_EQ(fixture.videoTrack().clips.at(2).timelineStartUs, 20'000'000);
    ASSERT_EQ(fixture.document.project().tracks.at(2).cues.size(), 1);
    EXPECT_EQ(fixture.document.project().tracks.at(2).cues.at(0), cue);
}

TEST(SmartSpeedEditor, RejectsMalformedSegmentsWithoutAnyPartialEdit)
{
    Fixture fixture;
    addPair(fixture);
    TimelineEditor editor(fixture.document);
    const SmartSpeedTarget target = targetFor(editor);
    const QList<QList<SpeedSegment>> invalid{
        {},
        {{0, 4'000'000, 2000}, {4'000'001, 8'000'000, 500}},
        {{0, 4'000'001, 2000}, {4'000'000, 8'000'000, 500}},
        {{0, 0, 2000}},
        {{0, 8'000'000, 1500}},
        {{0, 1'000, 4000}, {1'000, 8'000'000, 500}},
        {{1, 8'000'000, 500}},
        {{0, 7'999'999, 500}}};
    for (const auto &segments : invalid)
        expectRejectedWithoutChange(editor, fixture.document, target, segments);
}

TEST(SmartSpeedEditor, RejectsStaleLinkedAudioAndMembershipChanges)
{
    Fixture fixture;
    addPair(fixture);
    TimelineEditor editor(fixture.document);
    SmartSpeedTarget target = targetFor(editor);
    AudioParams changed = fixture.audioTrack().clips.at(0).audio;
    changed.volumeMilli = 1234;
    editor.setClipAudio(QStringLiteral("track-a1"), QStringLiteral("clip-a"), changed);
    expectRejectedWithoutChange(editor, fixture.document, target, defaultSegments());

    target = targetFor(editor);
    editor.unlinkClip(QStringLiteral("track-a1"), QStringLiteral("clip-a"));
    expectRejectedWithoutChange(editor, fixture.document, target, defaultSegments());
}

TEST(SmartSpeedEditor, RejectsChangedAssetPathsAndMissingClips)
{
    Fixture fixture;
    addPair(fixture);
    TimelineEditor editor(fixture.document);
    SmartSpeedTarget target = targetFor(editor);
    Project changed = fixture.document.project();
    changed.assets[1].path = QStringLiteral("C:/media/replaced.m4a");
    fixture.document.setProject(changed);
    expectRejectedWithoutChange(editor, fixture.document, target, defaultSegments());

    fixture.document.setProject(changed);
    target = targetFor(editor);
    editor.deleteClip(QStringLiteral("track-v1"), QStringLiteral("clip-v"), false);
    expectRejectedWithoutChange(editor, fixture.document, target, defaultSegments());
}

TEST(SmartSpeedEditor, RejectsLockedMisalignedMaskedAndInvalidTargets)
{
    Fixture lockedFixture;
    addPair(lockedFixture);
    Project locked = lockedFixture.document.project();
    locked.tracks[1].locked = true;
    lockedFixture.document.setProject(locked);
    TimelineEditor lockedEditor(lockedFixture.document);
    QString error;
    EXPECT_FALSE(lockedEditor.smartSpeedTarget(QStringLiteral("track-v1"),
                                               QStringLiteral("clip-v"), &error));
    EXPECT_FALSE(error.isEmpty());

    Fixture misaligned;
    addPair(misaligned, 1000, 8'000'000, 7'000'000);
    TimelineEditor misalignedEditor(misaligned.document);
    EXPECT_FALSE(misalignedEditor.smartSpeedTarget(QStringLiteral("track-v1"),
                                                   QStringLiteral("clip-v"), &error));

    Fixture masked;
    addPair(masked);
    Project project = masked.document.project();
    project.tracks[0].clips[0].removalLayerId = QStringLiteral("rl-1");
    RemovalLayer layer;
    layer.id = QStringLiteral("rl-1");
    layer.clipId = QStringLiteral("clip-v");
    layer.sourceInUs = 0;
    layer.sourceOutUs = 8'000'000;
    project.removalLayers.append(layer);
    masked.document.setProject(project);
    TimelineEditor maskedEditor(masked.document);
    EXPECT_FALSE(maskedEditor.smartSpeedTarget(QStringLiteral("track-v1"),
                                               QStringLiteral("clip-v"), &error));

    TimelineEditor editor(masked.document);
    EXPECT_FALSE(editor.smartSpeedTarget(QStringLiteral("track-a1"),
                                         QStringLiteral("clip-a"), &error));
    EXPECT_FALSE(editor.smartSpeedTarget(QStringLiteral("track-v1"),
                                         QStringLiteral("missing"), &error));
    expectRejectedWithoutChange(editor, masked.document, SmartSpeedTarget{},
                                defaultSegments());
}
