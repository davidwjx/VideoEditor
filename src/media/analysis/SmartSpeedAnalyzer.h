#pragma once

#include <functional>

#include <QString>

#include "MotionClassifier.h"

namespace VideoEditor {

class SmartSpeedAnalyzer {
public:
    MotionAnalysisResult analyze(
        const QString &path, int64_t sourceInUs, int64_t sourceOutUs,
        const MotionAnalysisParams &params,
        const std::function<bool()> &isCanceled = {},
        const std::function<void(int)> &onProgress = {}) const;
};

} // namespace VideoEditor
