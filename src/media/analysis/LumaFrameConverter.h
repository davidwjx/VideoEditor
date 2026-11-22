#pragma once

#include <QString>

#include "MotionClassifier.h"

struct AVFrame;

namespace VideoEditor {

bool convertToLumaFrame(const AVFrame *input, int maxEdge,
                        LumaFrame *output, QString *error = nullptr);

} // namespace VideoEditor
