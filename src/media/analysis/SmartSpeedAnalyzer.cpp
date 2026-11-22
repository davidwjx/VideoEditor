#include "SmartSpeedAnalyzer.h"

#include <algorithm>
#include <cstdlib>

#include <QtGlobal>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
}

#include "FfmpegError.h"
#include "LumaFrameConverter.h"

namespace VideoEditor {

namespace {

constexpr int64_t kSampleIntervalUs = 100'000;

MotionAnalysisResult canceledResult()
{
    return {{}, true, {}};
}

MotionAnalysisResult failedResult(const QString &message)
{
    return {{}, false, message};
}

bool canceled(const std::function<bool()> &callback)
{
    return callback && callback();
}

struct DecoderState {
    AVFormatContext *format = nullptr;
    AVCodecContext *codec = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    int videoStream = -1;
    bool drainSent = false;

    ~DecoderState()
    {
        if (frame)
            av_frame_free(&frame);
        if (packet)
            av_packet_free(&packet);
        if (codec)
            avcodec_free_context(&codec);
        if (format)
            avformat_close_input(&format);
    }

    bool open(const QString &path, QString *error)
    {
        const QByteArray utf8Path = path.toUtf8();
        int ret = avformat_open_input(&format, utf8Path.constData(), nullptr, nullptr);
        if (ret < 0) {
            if (error)
                *error = cannotOpenMessage(path, ret);
            return false;
        }
        ret = avformat_find_stream_info(format, nullptr);
        if (ret < 0) {
            if (error)
                *error = QStringLiteral("智能变速读取视频流失败：%1")
                             .arg(ffmpegErrorString(ret));
            return false;
        }
        videoStream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO,
                                          -1, -1, nullptr, 0);
        if (videoStream < 0) {
            if (error)
                *error = QStringLiteral("素材不包含可分析的视频流。");
            return false;
        }
        const AVCodec *decoder = avcodec_find_decoder(
            format->streams[videoStream]->codecpar->codec_id);
        if (!decoder) {
            if (error)
                *error = QStringLiteral("FFmpeg 不支持该素材的视频编码。");
            return false;
        }
        codec = avcodec_alloc_context3(decoder);
        packet = av_packet_alloc();
        frame = av_frame_alloc();
        if (!codec || !packet || !frame) {
            if (error)
                *error = QStringLiteral("无法分配智能变速解码资源。");
            return false;
        }
        ret = avcodec_parameters_to_context(codec,
                                            format->streams[videoStream]->codecpar);
        if (ret < 0) {
            if (error)
                *error = QStringLiteral("复制智能变速解码参数失败：%1")
                             .arg(ffmpegErrorString(ret));
            return false;
        }
        codec->pkt_timebase = format->streams[videoStream]->time_base;
        codec->thread_count = 0;
        ret = avcodec_open2(codec, decoder, nullptr);
        if (ret < 0) {
            if (error)
                *error = QStringLiteral("打开智能变速解码器失败：%1")
                             .arg(ffmpegErrorString(ret));
            return false;
        }
        return true;
    }

    bool seek(int64_t sourceInUs, QString *error)
    {
        const AVStream *stream = format->streams[videoStream];
        const int64_t timestamp = av_rescale_q(sourceInUs, AV_TIME_BASE_Q,
                                               stream->time_base);
        const int ret = av_seek_frame(format, videoStream, timestamp,
                                      AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            if (error)
                *error = QStringLiteral("智能变速定位源区间失败：%1")
                             .arg(ffmpegErrorString(ret));
            return false;
        }
        avcodec_flush_buffers(codec);
        drainSent = false;
        return true;
    }

    // Returns false for EOF with an empty error, and for failure with a message.
    bool next(const AVFrame **output, QString *error)
    {
        while (true) {
            int ret = avcodec_receive_frame(codec, frame);
            if (ret == 0) {
                *output = frame;
                frame = av_frame_alloc();
                if (!frame) {
                    if (error)
                        *error = QStringLiteral("无法分配下一运动分析帧。");
                    return false;
                }
                return true;
            }
            if (ret == AVERROR_EOF)
                return false;
            if (ret != AVERROR(EAGAIN)) {
                if (error)
                    *error = QStringLiteral("智能变速视频解码失败：%1")
                                 .arg(ffmpegErrorString(ret));
                return false;
            }

            const int readRet = av_read_frame(format, packet);
            if (readRet == AVERROR_EOF) {
                if (drainSent)
                    return false;
                ret = avcodec_send_packet(codec, nullptr);
                if (ret < 0) {
                    if (error)
                        *error = QStringLiteral("结束智能变速解码失败：%1")
                                     .arg(ffmpegErrorString(ret));
                    return false;
                }
                drainSent = true;
                continue;
            }
            if (readRet < 0) {
                if (error)
                    *error = QStringLiteral("读取智能变速视频包失败：%1")
                                 .arg(ffmpegErrorString(readRet));
                return false;
            }
            if (packet->stream_index == videoStream) {
                ret = avcodec_send_packet(codec, packet);
                av_packet_unref(packet);
                if (ret < 0 && ret != AVERROR(EAGAIN)) {
                    if (error)
                        *error = QStringLiteral("发送智能变速视频包失败：%1")
                                     .arg(ffmpegErrorString(ret));
                    return false;
                }
            } else {
                av_packet_unref(packet);
            }
        }
    }
};

int64_t framePtsUs(const AVFrame *frame, const AVStream *stream)
{
    int64_t timestamp = frame->best_effort_timestamp;
    if (timestamp == AV_NOPTS_VALUE)
        timestamp = frame->pts;
    return timestamp == AV_NOPTS_VALUE
        ? 0
        : av_rescale_q(timestamp, stream->time_base, AV_TIME_BASE_Q);
}

} // namespace

MotionAnalysisResult SmartSpeedAnalyzer::analyze(
    const QString &path, int64_t sourceInUs, int64_t sourceOutUs,
    const MotionAnalysisParams &params,
    const std::function<bool()> &isCanceled,
    const std::function<void(int)> &onProgress) const
{
    QString error;
    if (!validateMotionAnalysisParams(params, &error))
        return failedResult(error);
    if (path.isEmpty() || sourceInUs < 0 || sourceOutUs <= sourceInUs)
        return failedResult(QStringLiteral("智能变速素材路径或源区间无效。"));
    if (canceled(isCanceled))
        return canceledResult();

    DecoderState decoder;
    if (!decoder.open(path, &error) || !decoder.seek(sourceInUs, &error))
        return failedResult(error);
    const AVStream *stream = decoder.format->streams[decoder.videoStream];
    const int64_t durationUs = sourceOutUs - sourceInUs;
    auto report = [&](int64_t ptsUs) {
        if (!onProgress)
            return;
        const int percent = int(qBound<int64_t>(
            int64_t{0}, (ptsUs - sourceInUs) * 100 / durationUs, int64_t{99}));
        onProgress(percent);
    };

    QList<LumaFrame> samples;
    LumaFrame pending;
    bool hasPending = false;
    int64_t targetUs = sourceInUs;
    while (!canceled(isCanceled)) {
        const AVFrame *decoded = nullptr;
        if (!decoder.next(&decoded, &error)) {
            if (!error.isEmpty())
                return failedResult(error);
            break;
        }
        const int64_t ptsUs = framePtsUs(decoded, stream);
        report(ptsUs);
        if (canceled(isCanceled))
            return canceledResult();
        if (ptsUs < sourceInUs)
            continue;
        if (ptsUs >= sourceOutUs)
            break;

        LumaFrame current;
        if (!convertToLumaFrame(decoded, 160, &current, &error))
            return failedResult(error);
        current.ptsUs = ptsUs;
        if (!hasPending) {
            pending = std::move(current);
            hasPending = true;
            continue;
        }

        while (targetUs <= ptsUs && targetUs < sourceOutUs) {
            const int64_t pendingDistance = targetUs - pending.ptsUs;
            const int64_t currentDistance = ptsUs - targetUs;
            const LumaFrame &chosen =
                currentDistance < pendingDistance ? current : pending;
            // Sparse/VFR input can be nearest to the same frame for adjacent
            // targets. Keep one sample per source instant; segment endpoints
            // still force exact source-range coverage downstream.
            if (samples.isEmpty() || samples.last().ptsUs != chosen.ptsUs)
                samples.append(chosen);
            targetUs += kSampleIntervalUs;
        }
        pending = std::move(current);
    }
    if (canceled(isCanceled))
        return canceledResult();
    if (hasPending
        && (samples.isEmpty() || samples.last().ptsUs < pending.ptsUs)) {
        samples.append(pending);
    }
    if (samples.isEmpty())
        return failedResult(QStringLiteral("指定源区间没有可解码的视频帧。"));

    MotionAnalysisResult result = MotionClassifier().classify(
        samples, sourceInUs, sourceOutUs, params, isCanceled);
    if (result.ok() && onProgress)
        onProgress(100);
    return result;
}

} // namespace VideoEditor
