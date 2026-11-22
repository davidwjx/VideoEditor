#include "MotionClassifier.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include <QtGlobal>

namespace VideoEditor {

namespace {

constexpr std::array<double, 5> kEnterThresholds{0.90, 0.70, 0.50, 0.30, 0.15};
constexpr int kBlockSize = 8;
constexpr int kSearchRadius = 4;

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

MotionAnalysisResult canceledResult()
{
    return {{}, true, {}};
}

MotionAnalysisResult failedResult(const QString &message)
{
    return {{}, false, message};
}

bool isCanceled(const std::function<bool()> &callback)
{
    return callback && callback();
}

bool validFrame(const LumaFrame &frame)
{
    return frame.width > 0 && frame.height > 0 && frame.stride >= frame.width
           && frame.pixels.size()
                  >= size_t(frame.stride) * size_t(frame.height);
}

int blockVariance(const LumaFrame &frame, int left, int top)
{
    int sum = 0;
    int squareSum = 0;
    for (int y = 0; y < kBlockSize; ++y) {
        for (int x = 0; x < kBlockSize; ++x) {
            const int value = frame.pixels[
                size_t(top + y) * size_t(frame.stride) + size_t(left + x)];
            sum += value;
            squareSum += value * value;
        }
    }
    constexpr int count = kBlockSize * kBlockSize;
    const int mean = (sum + count / 2) / count;
    return qMax(0, (squareSum + count / 2) / count - mean * mean);
}

int64_t blockSad(const LumaFrame &previous, const LumaFrame &current,
                 int left, int top, int dx, int dy)
{
    int64_t sad = 0;
    for (int y = 0; y < kBlockSize; ++y) {
        const size_t previousRow =
            size_t(top + y) * size_t(previous.stride);
        const size_t currentRow =
            size_t(top + y + dy) * size_t(current.stride);
        for (int x = 0; x < kBlockSize; ++x) {
            sad += std::abs(int(previous.pixels[previousRow + size_t(left + x)])
                            - int(current.pixels[currentRow + size_t(left + x + dx)]));
        }
    }
    return sad;
}

double percentile(std::vector<double> values, double fraction)
{
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const size_t index = size_t(fraction * double(values.size() - 1));
    return values[index];
}

bool scorePair(const LumaFrame &previous, const LumaFrame &current,
               const std::function<bool()> &cancel, double *score)
{
    std::vector<double> displacements;
    int movingBlocks = 0;
    int64_t absoluteDifference = 0;

    for (int y = 0; y < previous.height; ++y) {
        const size_t previousRow = size_t(y) * size_t(previous.stride);
        const size_t currentRow = size_t(y) * size_t(current.stride);
        for (int x = 0; x < previous.width; ++x) {
            absoluteDifference += std::abs(
                int(previous.pixels[previousRow + size_t(x)])
                - int(current.pixels[currentRow + size_t(x)]));
        }
    }

    for (int top = kSearchRadius;
         top + kBlockSize + kSearchRadius <= previous.height;
         top += kBlockSize) {
        if (isCanceled(cancel))
            return false;
        for (int left = kSearchRadius;
             left + kBlockSize + kSearchRadius <= previous.width;
             left += kBlockSize) {
            if (blockVariance(previous, left, top) < 64)
                continue;
            const int64_t zeroSad = blockSad(previous, current, left, top, 0, 0);
            int64_t bestSad = zeroSad;
            int bestDx = 0;
            int bestDy = 0;
            for (int dy = -kSearchRadius; dy <= kSearchRadius; ++dy) {
                for (int dx = -kSearchRadius; dx <= kSearchRadius; ++dx) {
                    if (dx == 0 && dy == 0)
                        continue;
                    const int64_t sad =
                        blockSad(previous, current, left, top, dx, dy);
                    if (sad < bestSad) {
                        bestSad = sad;
                        bestDx = dx;
                        bestDy = dy;
                    }
                }
            }
            // A brightness shift must not become a spurious nonzero match.
            if (bestDx == 0 && bestDy == 0
                || bestSad * 100 >= zeroSad * 90) {
                bestDx = 0;
                bestDy = 0;
            }
            const double displacement = std::hypot(bestDx, bestDy);
            displacements.push_back(displacement);
            if (displacement >= 1.0)
                ++movingBlocks;
        }
    }

    const double movingFraction = displacements.empty()
        ? 0.0
        : double(movingBlocks) / double(displacements.size());
    const double displacementScore = percentile(displacements, 0.75) / 4.0;
    const double differenceScore =
        double(absoluteDifference)
        / double(qMax<qint64>(1, qint64(previous.width) * previous.height))
        / 64.0;
    *score = qBound(0.0,
                    displacementScore + 0.25 * differenceScore * movingFraction,
                    1.0);
    return true;
}

struct ClassifiedSpan {
    int64_t sourceInUs = 0;
    int64_t sourceOutUs = 0;
    bool motion = false;
};

int64_t spanDuration(const ClassifiedSpan &span)
{
    return span.sourceOutUs - span.sourceInUs;
}

void mergeShortSpans(QList<ClassifiedSpan> &spans, int64_t minimumUs)
{
    while (spans.size() > 1) {
        int shortIndex = -1;
        for (int i = 0; i < spans.size(); ++i) {
            if (spanDuration(spans[i]) < minimumUs) {
                shortIndex = i;
                break;
            }
        }
        if (shortIndex < 0)
            return;

        const bool hasPrevious = shortIndex > 0;
        const bool hasNext = shortIndex + 1 < spans.size();
        if (hasPrevious && hasNext
            && spans[shortIndex - 1].motion == spans[shortIndex + 1].motion) {
            spans[shortIndex - 1].sourceOutUs = spans[shortIndex + 1].sourceOutUs;
            spans.removeAt(shortIndex + 1);
            spans.removeAt(shortIndex);
            continue;
        }

        const bool mergeIntoPrevious = hasPrevious
            && (!hasNext
                || spanDuration(spans[shortIndex - 1])
                       >= spanDuration(spans[shortIndex + 1]));
        if (mergeIntoPrevious) {
            spans[shortIndex - 1].sourceOutUs = spans[shortIndex].sourceOutUs;
        } else {
            spans[shortIndex + 1].sourceInUs = spans[shortIndex].sourceInUs;
        }
        spans.removeAt(shortIndex);
    }
}

} // namespace

bool validateMotionAnalysisParams(const MotionAnalysisParams &params,
                                  QString *error)
{
    if (params.motionSpeedMilli < 250 || params.motionSpeedMilli > 1000)
        return fail(error, QStringLiteral("运动区倍速必须在 0.25–1x 之间。"));
    if (params.nonMotionSpeedMilli < 1000 || params.nonMotionSpeedMilli > 4000)
        return fail(error, QStringLiteral("非运动区倍速必须在 1–4x 之间。"));
    if (params.sensitivity < 1 || params.sensitivity > 5)
        return fail(error, QStringLiteral("运动灵敏度必须在 1–5 档之间。"));
    if (params.minSegmentUs < 500'000 || params.minSegmentUs > 5'000'000)
        return fail(error, QStringLiteral("最短区段必须在 0.5–5 秒之间。"));
    if (error)
        error->clear();
    return true;
}

MotionAnalysisResult buildSpeedSegments(
    const QList<MotionSample> &samples, int64_t sourceInUs, int64_t sourceOutUs,
    const MotionAnalysisParams &params, const std::function<bool()> &cancel)
{
    QString error;
    if (!validateMotionAnalysisParams(params, &error))
        return failedResult(error);
    if (sourceInUs < 0 || sourceOutUs <= sourceInUs)
        return failedResult(QStringLiteral("智能变速源区间无效。"));
    if (isCanceled(cancel))
        return canceledResult();
    if (samples.isEmpty())
        return failedResult(QStringLiteral("没有可用于运动分析的视频采样。"));

    QList<double> filtered;
    filtered.reserve(samples.size());
    int64_t previousPts = -1;
    for (int i = 0; i < samples.size(); ++i) {
        if (isCanceled(cancel))
            return canceledResult();
        const MotionSample &sample = samples[i];
        if (sample.ptsUs < sourceInUs || sample.ptsUs > sourceOutUs
            || sample.ptsUs <= previousPts) {
            return failedResult(QStringLiteral("运动分析采样时间无效。"));
        }
        if (!std::isfinite(sample.score) || sample.score < 0.0
            || sample.score > 1.0) {
            return failedResult(QStringLiteral("运动分析评分无效。"));
        }
        previousPts = sample.ptsUs;
        const double a = samples[qMax(0, i - 1)].score;
        const double b = sample.score;
        const double c = samples[qMin(samples.size() - 1, i + 1)].score;
        filtered.append(std::clamp(b, std::min(a, c), std::max(a, c)));
    }

    const double enter = kEnterThresholds[size_t(params.sensitivity - 1)];
    const double exit = enter * 0.65;
    QList<ClassifiedSpan> spans;
    bool motion = false;
    int64_t spanStart = sourceInUs;
    for (int i = 0; i < filtered.size(); ++i) {
        const bool nextMotion = motion ? filtered[i] > exit : filtered[i] >= enter;
        if (i > 0 && nextMotion != motion && samples[i].ptsUs > spanStart) {
            spans.append({spanStart, samples[i].ptsUs, motion});
            spanStart = samples[i].ptsUs;
        }
        motion = nextMotion;
    }
    if (sourceOutUs > spanStart)
        spans.append({spanStart, sourceOutUs, motion});
    if (spans.isEmpty())
        return failedResult(QStringLiteral("运动分析没有生成有效区段。"));

    if (sourceOutUs - sourceInUs < params.minSegmentUs) {
        int64_t motionDuration = 0;
        for (const ClassifiedSpan &span : spans) {
            if (span.motion)
                motionDuration += spanDuration(span);
        }
        const bool chooseMotion =
            motionDuration * 2 > sourceOutUs - sourceInUs;
        const int speed = chooseMotion ? params.motionSpeedMilli
                                       : params.nonMotionSpeedMilli;
        return {{SpeedSegment{sourceInUs, sourceOutUs, speed}}, false, {}};
    }

    mergeShortSpans(spans, params.minSegmentUs);
    MotionAnalysisResult result;
    for (const ClassifiedSpan &span : spans) {
        result.segments.append(SpeedSegment{
            span.sourceInUs, span.sourceOutUs,
            span.motion ? params.motionSpeedMilli : params.nonMotionSpeedMilli});
    }
    return result;
}

MotionAnalysisResult MotionClassifier::classify(
    const QList<LumaFrame> &frames, int64_t sourceInUs, int64_t sourceOutUs,
    const MotionAnalysisParams &params, const std::function<bool()> &cancel) const
{
    if (frames.isEmpty())
        return failedResult(QStringLiteral("没有可用于运动分析的视频帧。"));
    for (const LumaFrame &frame : frames) {
        if (!validFrame(frame))
            return failedResult(QStringLiteral("运动分析亮度帧尺寸或数据无效。"));
        if (frame.width != frames.first().width
            || frame.height != frames.first().height) {
            return failedResult(QStringLiteral("运动分析帧尺寸不一致。"));
        }
    }

    QList<MotionSample> samples;
    samples.reserve(frames.size());
    samples.append({frames.first().ptsUs, 0.0});
    for (int i = 1; i < frames.size(); ++i) {
        double score = 0.0;
        if (!scorePair(frames[i - 1], frames[i], cancel, &score))
            return canceledResult();
        samples.append({frames[i].ptsUs, score});
    }
    return buildSpeedSegments(samples, sourceInUs, sourceOutUs, params, cancel);
}

} // namespace VideoEditor
