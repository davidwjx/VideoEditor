#include "LumaFrameConverter.h"

#include <algorithm>
#include <cmath>
#include <memory>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace VideoEditor {

namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

} // namespace

bool convertToLumaFrame(const AVFrame *input, int maxEdge,
                        LumaFrame *output, QString *error)
{
    if (!input || !output)
        return fail(error, QStringLiteral("亮度帧转换参数为空。"));
    if (input->width <= 0 || input->height <= 0 || !input->data[0]
        || input->format < 0) {
        return fail(error, QStringLiteral("输入视频帧没有有效像素。"));
    }
    if (maxEdge < 16)
        return fail(error, QStringLiteral("运动分析缩放尺寸无效。"));

    LumaFrame converted;
    if (input->width >= input->height) {
        converted.width = std::min(maxEdge, input->width);
        converted.height = converted.width == input->width
            ? input->height
            : std::max(1, int(std::lround(double(input->height)
                                          * converted.width / input->width)));
    } else {
        converted.height = std::min(maxEdge, input->height);
        converted.width = converted.height == input->height
            ? input->width
            : std::max(1, int(std::lround(double(input->width)
                                          * converted.height / input->height)));
    }
    converted.stride = converted.width;
    converted.pixels.resize(size_t(converted.stride) * size_t(converted.height));

    struct SwsDeleter {
        void operator()(SwsContext *context) const { sws_freeContext(context); }
    };
    std::unique_ptr<SwsContext, SwsDeleter> scaler(sws_getContext(
        input->width, input->height, static_cast<AVPixelFormat>(input->format),
        converted.width, converted.height, AV_PIX_FMT_GRAY8,
        SWS_BILINEAR, nullptr, nullptr, nullptr));
    if (!scaler)
        return fail(error, QStringLiteral("无法创建运动分析亮度转换器。"));

    uint8_t *destination[4] = {converted.pixels.data(), nullptr, nullptr, nullptr};
    int destinationStride[4] = {converted.stride, 0, 0, 0};
    const int scaled = sws_scale(scaler.get(), input->data, input->linesize, 0,
                                 input->height, destination, destinationStride);
    if (scaled != converted.height)
        return fail(error, QStringLiteral("视频帧亮度转换失败。"));

    *output = std::move(converted);
    if (error)
        error->clear();
    return true;
}

} // namespace VideoEditor
