#include <gtest/gtest.h>

#include <memory>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include "LumaFrameConverter.h"

using namespace VideoEditor;

namespace {

struct FrameDeleter {
    void operator()(AVFrame *frame) const { av_frame_free(&frame); }
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

FramePtr makePaddedYuv444Frame(int width, int height)
{
    FramePtr frame(av_frame_alloc());
    if (!frame)
        return nullptr;
    frame->format = AV_PIX_FMT_YUV444P;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame.get(), 32) < 0)
        return nullptr;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < frame->linesize[0]; ++x)
            frame->data[0][y * frame->linesize[0] + x] = 0xEE;
        for (int x = 0; x < width; ++x)
            frame->data[0][y * frame->linesize[0] + x] = x < width / 2 ? 40 : 200;
        for (int plane = 1; plane <= 2; ++plane) {
            for (int x = 0; x < frame->linesize[plane]; ++x)
                frame->data[plane][y * frame->linesize[plane] + x] = 128;
        }
    }
    return frame;
}

} // namespace

TEST(LumaFrameConverter, OddGeometryAndPaddingProduceBoundedPackedLuma)
{
    FramePtr input = makePaddedYuv444Frame(321, 181);
    ASSERT_NE(input, nullptr);
    ASSERT_GT(input->linesize[0], input->width);

    LumaFrame output;
    QString error;
    ASSERT_TRUE(convertToLumaFrame(input.get(), 160, &output, &error))
        << error.toStdString();
    EXPECT_EQ(output.width, 160);
    EXPECT_EQ(output.height, 90);
    EXPECT_EQ(output.stride, 160);
    ASSERT_EQ(output.pixels.size(), size_t(160 * 90));
    EXPECT_LT(output.pixels.front(), 60);
    EXPECT_GT(output.pixels.back(), 180);
}

TEST(LumaFrameConverter, DoesNotUpscaleSmallInput)
{
    FramePtr input = makePaddedYuv444Frame(64, 64);
    ASSERT_NE(input, nullptr);
    LumaFrame output;
    QString error;
    ASSERT_TRUE(convertToLumaFrame(input.get(), 160, &output, &error))
        << error.toStdString();
    EXPECT_EQ(output.width, 64);
    EXPECT_EQ(output.height, 64);
}

TEST(LumaFrameConverter, RejectsInvalidArguments)
{
    LumaFrame output;
    QString error;
    EXPECT_FALSE(convertToLumaFrame(nullptr, 160, &output, &error));
    EXPECT_FALSE(error.isEmpty());
    FramePtr input = makePaddedYuv444Frame(64, 64);
    ASSERT_NE(input, nullptr);
    EXPECT_FALSE(convertToLumaFrame(input.get(), 8, &output, &error));
    EXPECT_FALSE(convertToLumaFrame(input.get(), 160, nullptr, &error));
}
