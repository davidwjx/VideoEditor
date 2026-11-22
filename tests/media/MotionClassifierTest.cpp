#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include "MotionClassifier.h"

using namespace VideoEditor;

namespace {

LumaFrame texturedFrame(int width, int height, int dx, int64_t ptsUs,
                        int brightness = 0)
{
    LumaFrame frame;
    frame.width = width;
    frame.height = height;
    frame.stride = width;
    frame.ptsUs = ptsUs;
    frame.pixels.resize(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int sx = ((x - dx) % width + width) % width;
            const int value = 16 + ((sx * 37 + y * 17 + (sx / 8) * 53) % 224);
            frame.pixels[size_t(y) * size_t(width) + size_t(x)] =
                uint8_t(std::clamp(value + brightness, 0, 255));
        }
    }
    return frame;
}

QList<MotionSample> constantScores(double score)
{
    return {{0, score}, {1'000'000, score}, {2'000'000, score},
            {4'000'000, score}};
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

TEST(MotionClassifier, StaticThenTranslationBecomesFastThenSlow)
{
    QList<LumaFrame> frames;
    for (int i = 0; i <= 80; ++i) {
        const int dx = i < 40 ? 0 : ((i - 40) % 2) * 2;
        frames.append(texturedFrame(96, 96, dx, i * 100'000));
    }
    const auto result = MotionClassifier().classify(
        frames, 0, 8'000'000, MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 2);
    EXPECT_EQ(result.segments[0].speedMilli, 2000);
    EXPECT_EQ(result.segments[1].speedMilli, 500);
    EXPECT_NEAR(result.segments[0].sourceOutUs, 4'000'000, 200'000);
    expectContinuous(result.segments, 0, 8'000'000);
}

TEST(MotionClassifier, GlobalBrightnessChangeDoesNotBecomeMotion)
{
    QList<LumaFrame> frames;
    for (int i = 0; i <= 30; ++i)
        frames.append(texturedFrame(96, 96, 0, i * 100'000, i * 2));
    const auto result = MotionClassifier().classify(
        frames, 0, 3'000'000, MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0].speedMilli, 2000);
}

TEST(MotionClassifier, SingleFrameProducesOneNonMotionSegment)
{
    const auto result = MotionClassifier().classify(
        {texturedFrame(96, 96, 0, 0)}, 0, 500'000,
        MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0], (SpeedSegment{0, 500'000, 2000}));
}

TEST(MotionClassifier, RejectsMismatchedFrameGeometry)
{
    const auto result = MotionClassifier().classify(
        {texturedFrame(96, 96, 0, 0), texturedFrame(64, 96, 0, 100'000)},
        0, 200'000, MotionAnalysisParams{});
    EXPECT_FALSE(result.ok());
    EXPECT_FALSE(result.error.isEmpty());
}

TEST(MotionClassifier, RejectsTruncatedPixels)
{
    LumaFrame truncated = texturedFrame(96, 96, 0, 0);
    truncated.pixels.resize(10);
    const auto result = MotionClassifier().classify(
        {truncated}, 0, 100'000, MotionAnalysisParams{});
    EXPECT_FALSE(result.ok());
    EXPECT_FALSE(result.error.isEmpty());
}

TEST(MotionSegments, HigherSensitivityClassifiesMoreMotion)
{
    auto low = buildSpeedSegments(constantScores(0.4), 0, 4'000'000, [] {
        MotionAnalysisParams p;
        p.sensitivity = 3;
        p.minSegmentUs = 500'000;
        return p;
    }());
    auto high = buildSpeedSegments(constantScores(0.4), 0, 4'000'000, [] {
        MotionAnalysisParams p;
        p.sensitivity = 4;
        p.minSegmentUs = 500'000;
        return p;
    }());
    ASSERT_TRUE(low.ok()) << low.error.toStdString();
    ASSERT_TRUE(high.ok()) << high.error.toStdString();
    ASSERT_EQ(low.segments.size(), 1);
    ASSERT_EQ(high.segments.size(), 1);
    EXPECT_EQ(low.segments[0].speedMilli, 2000);
    EXPECT_EQ(high.segments[0].speedMilli, 500);
}

TEST(MotionSegments, ExitThresholdPreventsBoundaryFlicker)
{
    const QList<MotionSample> samples{
        {0, 0.0}, {1'000'000, 0.6}, {2'000'000, 0.6},
        {3'000'000, 0.4}, {4'000'000, 0.2}, {5'000'000, 0.0}};
    MotionAnalysisParams params;
    params.minSegmentUs = 500'000;
    const auto result = buildSpeedSegments(samples, 0, 5'000'000, params);
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 3);
    EXPECT_EQ(result.segments[0], (SpeedSegment{0, 1'000'000, 2000}));
    EXPECT_EQ(result.segments[1], (SpeedSegment{1'000'000, 4'000'000, 500}));
    EXPECT_EQ(result.segments[2], (SpeedSegment{4'000'000, 5'000'000, 2000}));
}

TEST(MotionSegments, ExactCoverageAndDeterministicShortMerge)
{
    QList<MotionSample> samples;
    for (int i = 0; i <= 10; ++i) {
        const bool motion = i >= 5 && i <= 7;
        samples.append({i * 400'000, motion ? 1.0 : 0.0});
    }
    MotionAnalysisParams params;
    params.minSegmentUs = 1'500'000;
    const auto result = buildSpeedSegments(samples, 0, 4'000'000, params);
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    // The 1.2-second motion island merges into its longer still predecessor.
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0], (SpeedSegment{0, 4'000'000, 2000}));
    expectContinuous(result.segments, 0, 4'000'000);
}

TEST(MotionSegments, EdgeShortSegmentMergesWithOnlyNeighbor)
{
    const QList<MotionSample> samples{
        {0, 1.0}, {1'000'000, 0.0}, {2'000'000, 0.0},
        {3'000'000, 0.0}};
    MotionAnalysisParams params;
    params.minSegmentUs = 1'500'000;
    const auto result = buildSpeedSegments(samples, 0, 3'000'000, params);
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0].speedMilli, 2000);
}

TEST(MotionSegments, ShortWholeClipTieChoosesNonMotion)
{
    const QList<MotionSample> samples{{0, 1.0}, {1'000'000, 0.0}};
    MotionAnalysisParams params;
    params.minSegmentUs = 3'000'000;
    const auto result = buildSpeedSegments(samples, 0, 2'000'000, params);
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0], (SpeedSegment{0, 2'000'000, 2000}));
}

TEST(MotionSegments, CancellationIsDistinctFromFailure)
{
    const auto result = buildSpeedSegments(
        constantScores(0.0), 0, 4'000'000, MotionAnalysisParams{},
        [] { return true; });
    EXPECT_TRUE(result.canceled);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.error.isEmpty());
}

TEST(MotionSegments, RejectsMalformedSamples)
{
    EXPECT_FALSE(buildSpeedSegments({}, 0, 1'000'000,
                                    MotionAnalysisParams{}).ok());
    EXPECT_FALSE(buildSpeedSegments(constantScores(0.0), 0, 0,
                                    MotionAnalysisParams{}).ok());
    EXPECT_FALSE(buildSpeedSegments(
                     {{0, 0.0}, {0, 1.0}}, 0, 1'000'000,
                     MotionAnalysisParams{}).ok());
    EXPECT_FALSE(buildSpeedSegments(
                     {{0, 0.0}, {2'000'000, 1.0}}, 0, 1'000'000,
                     MotionAnalysisParams{}).ok());
    EXPECT_FALSE(buildSpeedSegments(
                     {{0, std::numeric_limits<double>::quiet_NaN()}},
                     0, 1'000'000, MotionAnalysisParams{}).ok());
}

TEST(MotionSegments, RejectsInvalidParameters)
{
    const auto invalid = [](auto mutate) {
        MotionAnalysisParams params;
        mutate(params);
        QString error;
        EXPECT_FALSE(validateMotionAnalysisParams(params, &error));
        EXPECT_FALSE(error.isEmpty());
    };
    invalid([](MotionAnalysisParams &p) { p.motionSpeedMilli = 249; });
    invalid([](MotionAnalysisParams &p) { p.motionSpeedMilli = 1001; });
    invalid([](MotionAnalysisParams &p) { p.nonMotionSpeedMilli = 999; });
    invalid([](MotionAnalysisParams &p) { p.nonMotionSpeedMilli = 4001; });
    invalid([](MotionAnalysisParams &p) { p.sensitivity = 0; });
    invalid([](MotionAnalysisParams &p) { p.sensitivity = 6; });
    invalid([](MotionAnalysisParams &p) { p.minSegmentUs = 499'999; });
    invalid([](MotionAnalysisParams &p) { p.minSegmentUs = 5'000'001; });
}
