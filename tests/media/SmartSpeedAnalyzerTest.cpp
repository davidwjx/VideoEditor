#include <gtest/gtest.h>

#include <atomic>
#include <vector>

#include <QDir>
#include <QFileInfo>

#include "SmartSpeedAnalyzer.h"

using namespace VideoEditor;

namespace {

QString fixture(const QString &name)
{
    return QDir(QStringLiteral(VIDEOEDITOR_FIXTURE_DIR)).filePath(name);
}

void expectContinuous(const QList<SpeedSegment> &segments,
                      int64_t sourceInUs, int64_t sourceOutUs)
{
    ASSERT_FALSE(segments.isEmpty());
    EXPECT_EQ(segments.first().sourceInUs, sourceInUs);
    EXPECT_EQ(segments.last().sourceOutUs, sourceOutUs);
    for (int i = 0; i < segments.size(); ++i) {
        EXPECT_GT(segments[i].sourceOutUs, segments[i].sourceInUs);
        if (i > 0)
            EXPECT_EQ(segments[i].sourceInUs, segments[i - 1].sourceOutUs);
    }
}

} // namespace

TEST(SmartSpeedAnalyzer, RealFixtureBecomesFastStaticThenSlowMotion)
{
    const QString path = fixture(QStringLiteral("motion8s.mp4"));
    ASSERT_TRUE(QFileInfo::exists(path)) << path.toStdString();
    std::vector<int> progress;
    const auto result = SmartSpeedAnalyzer().analyze(
        path, 0, 8'000'000, MotionAnalysisParams{}, {},
        [&progress](int value) { progress.push_back(value); });
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_GE(result.segments.size(), 2);
    EXPECT_EQ(result.segments.first().speedMilli, 2000);
    EXPECT_EQ(result.segments.last().speedMilli, 500);
    EXPECT_NEAR(result.segments.first().sourceOutUs, 4'000'000, 300'000);
    expectContinuous(result.segments, 0, 8'000'000);
    ASSERT_FALSE(progress.empty());
    EXPECT_EQ(progress.back(), 100);
    for (size_t i = 1; i < progress.size(); ++i)
        EXPECT_GE(progress[i], progress[i - 1]);
}

TEST(SmartSpeedAnalyzer, TrimmedRangeUsesAbsoluteSourceTimes)
{
    const auto result = SmartSpeedAnalyzer().analyze(
        fixture(QStringLiteral("motion8s.mp4")), 4'000'000, 8'000'000,
        MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    expectContinuous(result.segments, 4'000'000, 8'000'000);
    for (const SpeedSegment &segment : result.segments)
        EXPECT_EQ(segment.speedMilli, 500);
}

TEST(SmartSpeedAnalyzer, VfrInputStillProducesContinuousSourceCoverage)
{
    const auto result = SmartSpeedAnalyzer().analyze(
        fixture(QStringLiteral("vfr.mp4")), 0, 3'000'000,
        MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    expectContinuous(result.segments, 0, 3'000'000);
}

TEST(SmartSpeedAnalyzer, LowFpsNearestSamplesDoNotRepeatPts)
{
    const QString path = fixture(QStringLiteral("lowfps5.mp4"));
    ASSERT_TRUE(QFileInfo::exists(path)) << path.toStdString();
    const auto result = SmartSpeedAnalyzer().analyze(
        path, 0, 2'000'000, MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    expectContinuous(result.segments, 0, 2'000'000);
}

TEST(SmartSpeedAnalyzer, CorruptInputFailsWithoutSegments)
{
    const auto result = SmartSpeedAnalyzer().analyze(
        fixture(QStringLiteral("corrupt.mp4")), 0, 1'000'000,
        MotionAnalysisParams{});
    EXPECT_FALSE(result.ok());
    EXPECT_FALSE(result.canceled);
    EXPECT_FALSE(result.error.isEmpty());
    EXPECT_TRUE(result.segments.isEmpty());
}

TEST(SmartSpeedAnalyzer, RejectsInvalidRangeBeforeOpening)
{
    const auto result = SmartSpeedAnalyzer().analyze(
        QStringLiteral("does-not-exist.mp4"), 1'000'000, 1'000'000,
        MotionAnalysisParams{});
    EXPECT_FALSE(result.ok());
    EXPECT_FALSE(result.error.isEmpty());
}

TEST(SmartSpeedAnalyzer, ProgressCallbackCanCancelDecode)
{
    std::atomic_bool cancel = false;
    const auto result = SmartSpeedAnalyzer().analyze(
        fixture(QStringLiteral("motion8s.mp4")), 0, 8'000'000,
        MotionAnalysisParams{}, [&cancel] { return cancel.load(); },
        [&cancel](int percent) {
            if (percent >= 10)
                cancel.store(true);
        });
    EXPECT_TRUE(result.canceled);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.error.isEmpty());
    EXPECT_TRUE(result.segments.isEmpty());
}
