#include <gtest/gtest.h>

#include <atomic>
#include <memory>

#include <QDir>
#include <QSignalSpy>
#include <QThread>
#include <QtTest>

#include "SmartSpeedController.h"

using namespace VideoEditor;

namespace {

QString fixturePath(const QString &name)
{
    return QDir(QStringLiteral(VIDEOEDITOR_FIXTURE_DIR)).filePath(name);
}

Asset makeAsset(const QString &id, const QString &path)
{
    MediaInfo info;
    info.path = path;
    info.container = QStringLiteral("MP4");
    info.videoCodec = QStringLiteral("h264");
    info.width = 320;
    info.height = 240;
    info.frameRate = Rational{30, 1};
    info.durationUs = 8'000'000;
    info.hasAudio = true;
    info.hasVideo = true;
    info.kind = MediaKind::Video;
    info.supported = true;
    return Asset{id, path, info, {}};
}

Clip makeClip(const QString &id, const QString &assetId, const QString &linkId)
{
    Clip clip;
    clip.id = id;
    clip.assetId = assetId;
    clip.linkId = linkId;
    clip.sourceInUs = 0;
    clip.sourceOutUs = 8'000'000;
    clip.timelineStartUs = 0;
    return clip;
}

struct Fixture {
    Fixture()
    {
        document.setProject(Project{});
        document.addAsset(makeAsset(QStringLiteral("asset-v"),
                                    fixturePath(QStringLiteral("motion8s.mp4"))));
        document.addAsset(makeAsset(QStringLiteral("asset-a"),
                                    fixturePath(QStringLiteral("bgm.m4a"))));
        TimelineEditor editor(document);
        editor.addClip(QStringLiteral("track-v1"),
                       makeClip(QStringLiteral("clip-v"), QStringLiteral("asset-v"),
                                QStringLiteral("link-1")));
        editor.addClip(QStringLiteral("track-a1"),
                       makeClip(QStringLiteral("clip-a"), QStringLiteral("asset-a"),
                                QStringLiteral("link-1")));
    }

    ProjectDocument document;
};

MotionAnalysisResult twoSegments(const MotionAnalysisParams &params,
                                 int64_t sourceInUs = 0,
                                 int64_t sourceOutUs = 8'000'000)
{
    const int64_t middle = sourceInUs + (sourceOutUs - sourceInUs) / 2;
    return {{{sourceInUs, middle, params.nonMotionSpeedMilli},
             {middle, sourceOutUs, params.motionSpeedMilli}},
            false, {}};
}

struct BlockingState {
    std::atomic_bool started = false;
    std::atomic_bool release = false;
    std::atomic_bool exited = false;
    std::atomic_int calls = 0;
};

SmartSpeedController::AnalyzeFn blockingAnalyzer(std::shared_ptr<BlockingState> state)
{
    return [state](const QString &, int64_t inUs, int64_t outUs,
                   const MotionAnalysisParams &params,
                   const std::function<bool()> &cancel,
                   const std::function<void(int)> &progress) {
        ++state->calls;
        state->started.store(true);
        if (progress)
            progress(10);
        while (!state->release.load() && (!cancel || !cancel()))
            QThread::msleep(2);
        state->exited.store(true);
        if (cancel && cancel())
            return MotionAnalysisResult{{}, true, {}};
        return twoSegments(params, inUs, outUs);
    };
}

void setAudioVolume(ProjectDocument &document, int value)
{
    const Clip &audio = document.project().tracks.at(1).clips.at(0);
    AudioParams params = audio.audio;
    params.volumeMilli = value;
    TimelineEditor editor(document);
    editor.setClipAudio(QStringLiteral("track-a1"), audio.id, params);
}

} // namespace

TEST(SmartSpeedController, AppliesInjectedAnalysisWithQueuedProgress)
{
    Fixture fixture;
    SmartSpeedController controller(fixture.document);
    controller.setMotionSpeedMilli(750);
    controller.setNonMotionSpeedMilli(3000);
    controller.setSensitivity(5);
    controller.setMinSegmentMs(2000);
    controller.setAnalyzerForTest([](const QString &, int64_t inUs, int64_t outUs,
                                     const MotionAnalysisParams &params,
                                     const std::function<bool()> &,
                                     const std::function<void(int)> &progress) {
        if (progress)
            progress(40);
        return twoSegments(params, inUs, outUs);
    });
    QSignalSpy applied(&controller, &SmartSpeedController::applied);
    QSignalSpy finished(&controller, &SmartSpeedController::finished);

    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    EXPECT_TRUE(controller.running());
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_TRUE(finished.at(0).at(0).toBool());
    QTRY_COMPARE(applied.count(), 1);
    EXPECT_EQ(applied.at(0).at(0).toString(), QStringLiteral("clip-v"));
    EXPECT_FALSE(controller.running());
    EXPECT_EQ(controller.progress(), 100);
    EXPECT_EQ(fixture.document.project().tracks.at(0).clips.size(), 2);
    EXPECT_EQ(fixture.document.project().tracks.at(1).clips.size(), 2);
    EXPECT_EQ(fixture.document.project().tracks.at(0).clips.at(0).speedMilli, 3000);
    EXPECT_EQ(fixture.document.project().tracks.at(0).clips.at(1).speedMilli, 750);
}

TEST(SmartSpeedController, RejectsInvalidParametersAndMissingTarget)
{
    Fixture fixture;
    SmartSpeedController controller(fixture.document);
    controller.setMotionSpeedMilli(1001);
    EXPECT_FALSE(controller.start(QStringLiteral("clip-v")));
    EXPECT_FALSE(controller.statusText().isEmpty());
    EXPECT_FALSE(controller.running());
    controller.setMotionSpeedMilli(500);
    EXPECT_FALSE(controller.start(QStringLiteral("missing")));
    EXPECT_FALSE(controller.statusText().isEmpty());
}

TEST(SmartSpeedController, SecondStartDoesNotCreateAnotherWorker)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest(blockingAnalyzer(state));
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_VERIFY(state->started.load());
    EXPECT_FALSE(controller.start(QStringLiteral("clip-v")));
    EXPECT_EQ(state->calls.load(), 1);
    state->release.store(true);
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_TRUE(finished.at(0).at(0).toBool());
}

TEST(SmartSpeedController, LinkedAudioEditMakesCompletedResultStale)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest(blockingAnalyzer(state));
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_VERIFY(state->started.load());

    setAudioVolume(fixture.document, 1234);
    const Project before = fixture.document.project();
    const int undoIndex = fixture.document.undoStack()->index();
    state->release.store(true);
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_FALSE(finished.at(0).at(0).toBool());
    EXPECT_TRUE(controller.statusText().contains(QStringLiteral("修改")));
    EXPECT_EQ(fixture.document.project(), before);
    EXPECT_EQ(fixture.document.undoStack()->index(), undoIndex);
}

TEST(SmartSpeedController, UnrelatedEditDoesNotInvalidateTarget)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest(blockingAnalyzer(state));
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_VERIFY(state->started.load());

    TimelineEditor editor(fixture.document);
    SubtitleCue cue;
    cue.id = QStringLiteral("cue-unrelated");
    cue.startUs = 0;
    cue.endUs = 1'000'000;
    cue.text = QStringLiteral("无关编辑");
    ASSERT_FALSE(editor.addSubtitleCue(QStringLiteral("track-s1"), cue).isEmpty());
    state->release.store(true);
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_TRUE(finished.at(0).at(0).toBool());
    EXPECT_EQ(fixture.document.project().tracks.at(0).clips.size(), 2);
    EXPECT_EQ(fixture.document.project().tracks.at(2).cues.size(), 1);
}

TEST(SmartSpeedController, AnalyzerErrorDoesNotChangeProject)
{
    Fixture fixture;
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest([](const QString &, int64_t, int64_t,
                                     const MotionAnalysisParams &,
                                     const std::function<bool()> &,
                                     const std::function<void(int)> &) {
        return MotionAnalysisResult{{}, false, QStringLiteral("测试解码失败")};
    });
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    const Project before = fixture.document.project();
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_FALSE(finished.at(0).at(0).toBool());
    EXPECT_EQ(controller.statusText(), QStringLiteral("测试解码失败"));
    EXPECT_EQ(fixture.document.project(), before);
}

TEST(SmartSpeedController, CancelFinishesWithoutEditing)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest(blockingAnalyzer(state));
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    const Project before = fixture.document.project();
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_VERIFY(state->started.load());
    controller.cancel();
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_FALSE(finished.at(0).at(0).toBool());
    EXPECT_FALSE(controller.running());
    EXPECT_TRUE(state->exited.load());
    EXPECT_EQ(fixture.document.project(), before);
    EXPECT_EQ(controller.statusText(), QStringLiteral("已取消智能变速。"));
}

TEST(SmartSpeedController, ProjectReplacementCancelsAndJoins)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    SmartSpeedController controller(fixture.document);
    controller.setAnalyzerForTest(blockingAnalyzer(state));
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_VERIFY(state->started.load());
    fixture.document.setProject(Project{});
    EXPECT_TRUE(state->exited.load());
    EXPECT_FALSE(controller.running());
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_FALSE(finished.at(0).at(0).toBool());
}

TEST(SmartSpeedController, DestructorCancelsAndJoinsRunningWorker)
{
    Fixture fixture;
    auto state = std::make_shared<BlockingState>();
    {
        auto controller = std::make_unique<SmartSpeedController>(fixture.document);
        controller->setAnalyzerForTest(blockingAnalyzer(state));
        ASSERT_TRUE(controller->start(QStringLiteral("clip-v")));
        QTRY_VERIFY(state->started.load());
        controller.reset();
    }
    EXPECT_TRUE(state->exited.load());
}

TEST(SmartSpeedController, UsesRealAnalyzerByDefault)
{
    Fixture fixture;
    SmartSpeedController controller(fixture.document);
    QSignalSpy finished(&controller, &SmartSpeedController::finished);
    ASSERT_TRUE(controller.start(QStringLiteral("clip-v")));
    QTRY_COMPARE(finished.count(), 1);
    EXPECT_TRUE(finished.at(0).at(0).toBool())
        << controller.statusText().toStdString();
    EXPECT_EQ(fixture.document.project().tracks.at(0).clips.size(), 2);
}
