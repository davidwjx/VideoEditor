#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <QTemporaryDir>

#include "ExportTestProject.h"
#include "OfflineFrameRenderer.h"
#include "ProjectDocument.h"
#include "SmartSpeedAnalyzer.h"
#include "TimelineEditor.h"
#include "TimelineEvaluator.h"

using namespace VideoEditor;

namespace {

struct ParitySample {
    int64_t timelineUs = 0;
    std::vector<uint8_t> reference;
};

} // namespace

TEST(SmartSpeedExport, PreviewPixelsAndExportTimingMatchGeneratedSegments)
{
    QString error;
    if (!d3d11Available(&error))
        GTEST_SKIP() << error.toStdString();

    Project project = makeSmartSpeedExportProject(
        QStringLiteral(VIDEOEDITOR_FIXTURE_DIR));
    const Asset *video = project.assetById(QStringLiteral("v1"));
    const Asset *audio = project.assetById(QStringLiteral("a1"));
    ASSERT_NE(video, nullptr);
    ASSERT_NE(audio, nullptr);
    ASSERT_TRUE(video->info.hasVideo);
    ASSERT_TRUE(audio->info.hasAudio);

    ProjectDocument document;
    document.setProject(project);
    TimelineEditor editor(document);
    const auto target = editor.smartSpeedTarget(
        QStringLiteral("track-v1"), QStringLiteral("vc1"), &error);
    ASSERT_TRUE(target.has_value()) << error.toStdString();
    const MotionAnalysisResult analysis = SmartSpeedAnalyzer().analyze(
        video->path, 0, 8'000'000, MotionAnalysisParams{});
    ASSERT_TRUE(analysis.ok()) << analysis.error.toStdString();
    ASSERT_GE(analysis.segments.size(), 2);
    ASSERT_TRUE(editor.applySmartSpeed(*target, analysis.segments, &error))
        << error.toStdString();
    project = document.project();

    const Track *videoTrack = document.trackById(QStringLiteral("track-v1"));
    const Track *audioTrack = document.trackById(QStringLiteral("track-a1"));
    ASSERT_NE(videoTrack, nullptr);
    ASSERT_NE(audioTrack, nullptr);
    ASSERT_EQ(videoTrack->clips.size(), analysis.segments.size());
    ASSERT_EQ(audioTrack->clips.size(), analysis.segments.size());
    for (int i = 0; i < videoTrack->clips.size(); ++i) {
        const Clip &v = videoTrack->clips.at(i);
        const Clip &a = audioTrack->clips.at(i);
        EXPECT_FALSE(v.preservePitch);
        EXPECT_FALSE(a.preservePitch);
        EXPECT_EQ(v.sourceInUs, a.sourceInUs);
        EXPECT_EQ(v.sourceOutUs, a.sourceOutUs);
        EXPECT_EQ(v.timelineStartUs, a.timelineStartUs);
        EXPECT_EQ(v.timelineEndUs(), a.timelineEndUs());
        EXPECT_EQ(v.speedMilli, a.speedMilli);
    }
    EXPECT_EQ(videoTrack->clips.first().speedMilli, 2000);
    EXPECT_EQ(videoTrack->clips.last().speedMilli, 500);

    const int64_t durationUs = TimelineEvaluator(project).durationUs();
    EXPECT_NEAR(durationUs, 10'000'000, 500'000);
    const Clip &fast = videoTrack->clips.first();
    const Clip &slow = videoTrack->clips.last();
    const auto frameMiddle = [](const Clip &clip) {
        const int64_t middle = clip.timelineStartUs + clip.timelineDurationUs() / 2;
        return framesToMicros(microsToFrames(middle, Rational{30, 1}),
                              Rational{30, 1});
    };
    const QList<int64_t> sampleTimes{frameMiddle(fast), frameMiddle(slow)};

    OfflineFrameRenderer renderer;
    ASSERT_TRUE(renderer.open(project, 320, 180, &error)) << error.toStdString();
    QList<ParitySample> parity;
    for (const int64_t timeUs : sampleTimes) {
        ParitySample sample;
        sample.timelineUs = timeUs;
        ASSERT_TRUE(renderer.renderFrame(timeUs, &sample.reference, &error))
            << error.toStdString();
        ASSERT_EQ(sample.reference.size(), size_t(320 * 180 * 4));
        parity.append(std::move(sample));
    }

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ExportSettings settings;
    settings.codec = ExportVideoCodec::Mpeg4Part2;
    settings.width = 320;
    settings.height = 180;
    settings.fps = Rational{30, 1};
    settings.rateControl = ExportRateControl::Bitrate;
    settings.bitrateKbps = 6000;
    settings.outputPath = dir.filePath(QStringLiteral("smart-speed.mp4"));
    settings.segmentTargetUs = 500'000;
    const EncoderCatalog catalog =
        detectEncodersForTest(settings.width, settings.height, settings.fps);
    const ExportResult result =
        runExportForTest(project, settings, catalog, false, {});
    ASSERT_TRUE(result.ok) << result.error.toStdString();
    ASSERT_TRUE(result.validation.ok) << result.validation.error.toStdString();
    EXPECT_EQ(result.validation.videoPacketCount,
              microsToFrames(durationUs, settings.fps));
    EXPECT_LE(std::llabs(result.validation.audioDurationUs
                         - result.validation.videoDurationUs),
              33'334);

    for (const ParitySample &sample : parity) {
        const std::vector<uint8_t> decoded = decodeFrameRgba(
            settings.outputPath, sample.timelineUs, 320, 180, &error);
        ASSERT_FALSE(decoded.empty()) << error.toStdString();
        const double psnr = psnrRgba(sample.reference, decoded, 320, 180);
        EXPECT_GE(psnr, 25.0)
            << "preview/export mismatch at " << sample.timelineUs << " us";
    }
}
