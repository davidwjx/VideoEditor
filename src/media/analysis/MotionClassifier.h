#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <QList>
#include <QMetaType>
#include <QString>

#include "Timeline.h"

namespace VideoEditor {

struct LumaFrame {
    int width = 0;
    int height = 0;
    int stride = 0;
    int64_t ptsUs = 0;
    std::vector<uint8_t> pixels;
};

struct MotionSample {
    int64_t ptsUs = 0;
    double score = 0.0;
};

struct MotionAnalysisParams {
    int motionSpeedMilli = 500;
    int nonMotionSpeedMilli = 2000;
    int sensitivity = 3;
    int64_t minSegmentUs = 1'000'000;
};

struct MotionAnalysisResult {
    QList<SpeedSegment> segments;
    bool canceled = false;
    QString error;

    bool ok() const
    {
        return !canceled && error.isEmpty() && !segments.isEmpty();
    }
};

bool validateMotionAnalysisParams(const MotionAnalysisParams &params,
                                  QString *error = nullptr);

MotionAnalysisResult buildSpeedSegments(
    const QList<MotionSample> &samples, int64_t sourceInUs, int64_t sourceOutUs,
    const MotionAnalysisParams &params,
    const std::function<bool()> &isCanceled = {});

class MotionClassifier {
public:
    MotionAnalysisResult classify(
        const QList<LumaFrame> &frames, int64_t sourceInUs, int64_t sourceOutUs,
        const MotionAnalysisParams &params,
        const std::function<bool()> &isCanceled = {}) const;
};

} // namespace VideoEditor

Q_DECLARE_METATYPE(VideoEditor::MotionAnalysisResult)
