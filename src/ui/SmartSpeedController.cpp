#include "SmartSpeedController.h"

#include <utility>

#include <QThread>

#include "SmartSpeedAnalyzer.h"

namespace VideoEditor {

namespace {

class SmartSpeedWorker : public QObject {
    Q_OBJECT

public:
    SmartSpeedWorker(SmartSpeedTarget target, MotionAnalysisParams params,
                     SmartSpeedController::AnalyzeFn analyzer,
                     std::shared_ptr<std::atomic_bool> cancel)
        : m_target(std::move(target))
        , m_params(params)
        , m_analyzer(std::move(analyzer))
        , m_cancel(std::move(cancel))
    {
    }

public slots:
    void run()
    {
        const auto cancel = [cancel = m_cancel] { return cancel->load(); };
        const auto progress = [this](int value) { emit this->progress(value); };
        const MotionAnalysisResult result = m_analyzer(
            m_target.assetPath, m_target.originalClips.first().sourceInUs,
            m_target.originalClips.first().sourceOutUs, m_params, cancel, progress);
        emit completed(result);
    }

signals:
    void progress(int value);
    void completed(VideoEditor::MotionAnalysisResult result);

private:
    SmartSpeedTarget m_target;
    MotionAnalysisParams m_params;
    SmartSpeedController::AnalyzeFn m_analyzer;
    std::shared_ptr<std::atomic_bool> m_cancel;
};

SmartSpeedController::AnalyzeFn productionAnalyzer()
{
    return [](const QString &path, int64_t sourceInUs, int64_t sourceOutUs,
              const MotionAnalysisParams &params,
              const std::function<bool()> &cancel,
              const std::function<void(int)> &progress) {
        return SmartSpeedAnalyzer().analyze(path, sourceInUs, sourceOutUs,
                                            params, cancel, progress);
    };
}

} // namespace

SmartSpeedController::SmartSpeedController(ProjectDocument &document, QObject *parent)
    : QObject(parent)
    , m_document(document)
    , m_editor(document)
    , m_analyzer(productionAnalyzer())
{
    qRegisterMetaType<MotionAnalysisResult>();
    connect(&m_document, &ProjectDocument::projectReplaced,
            this, [this] { cancelAndWait(); });
}

SmartSpeedController::~SmartSpeedController()
{
    cancelAndWait();
}

void SmartSpeedController::setMotionSpeedMilli(int value)
{
    if (m_motionSpeedMilli == value)
        return;
    m_motionSpeedMilli = value;
    emit paramsChanged();
}

void SmartSpeedController::setNonMotionSpeedMilli(int value)
{
    if (m_nonMotionSpeedMilli == value)
        return;
    m_nonMotionSpeedMilli = value;
    emit paramsChanged();
}

void SmartSpeedController::setSensitivity(int value)
{
    if (m_sensitivity == value)
        return;
    m_sensitivity = value;
    emit paramsChanged();
}

void SmartSpeedController::setMinSegmentMs(int value)
{
    if (m_minSegmentMs == value)
        return;
    m_minSegmentMs = value;
    emit paramsChanged();
}

MotionAnalysisParams SmartSpeedController::parameters() const
{
    MotionAnalysisParams params;
    params.motionSpeedMilli = m_motionSpeedMilli;
    params.nonMotionSpeedMilli = m_nonMotionSpeedMilli;
    params.sensitivity = m_sensitivity;
    params.minSegmentUs = int64_t(m_minSegmentMs) * 1000;
    return params;
}

bool SmartSpeedController::start(const QString &clipId)
{
    if (m_running) {
        setStatus(QStringLiteral("正在分析当前片段，请等待完成或先取消。"));
        return false;
    }
    reapFinishedThread();

    const MotionAnalysisParams params = parameters();
    QString error;
    if (!validateMotionAnalysisParams(params, &error)) {
        setStatus(error);
        return false;
    }

    QString trackId;
    for (const Track &track : m_document.project().tracks) {
        for (const Clip &clip : track.clips) {
            if (clip.id == clipId) {
                trackId = track.id;
                break;
            }
        }
        if (!trackId.isEmpty())
            break;
    }
    if (trackId.isEmpty()) {
        setStatus(QStringLiteral("请选中一个有效的视频片段。"));
        return false;
    }

    auto target = m_editor.smartSpeedTarget(trackId, clipId, &error);
    if (!target) {
        setStatus(error);
        return false;
    }
    target->motionSpeedMilli = params.motionSpeedMilli;
    target->nonMotionSpeedMilli = params.nonMotionSpeedMilli;

    ++m_generation;
    const quint64 generation = m_generation;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    if (m_targetClipId != clipId) {
        m_targetClipId = clipId;
        emit targetChanged();
    }
    setProgress(0);
    setStatus(QStringLiteral("正在分析画面运动…"));
    setRunning(true);

    auto *thread = new QThread(this);
    m_thread = thread;
    auto *worker = new SmartSpeedWorker(*target, params, m_analyzer, m_cancel);
    worker->moveToThread(thread);
    connect(thread, &QThread::started, worker, &SmartSpeedWorker::run);
    connect(worker, &SmartSpeedWorker::progress, this,
            [this, generation](int value) {
                if (generation == m_generation && m_running)
                    setProgress(value);
            });
    connect(worker, &SmartSpeedWorker::completed, this,
            [this, generation, target = *target](const MotionAnalysisResult &result) {
                handleCompleted(generation, target, result);
            });
    connect(worker, &SmartSpeedWorker::completed, thread, &QThread::quit);
    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, thread] {
        if (m_thread == thread)
            m_thread = nullptr;
        thread->deleteLater();
    });
    thread->start();
    return true;
}

void SmartSpeedController::cancel()
{
    if (!m_running)
        return;
    if (m_cancel)
        m_cancel->store(true);
    setStatus(QStringLiteral("正在取消智能变速…"));
}

void SmartSpeedController::setAnalyzerForTest(AnalyzeFn analyzer)
{
    if (m_running)
        return;
    reapFinishedThread();
    m_analyzer = analyzer ? std::move(analyzer) : productionAnalyzer();
}

void SmartSpeedController::reapFinishedThread()
{
    if (!m_thread || m_running)
        return;
    m_thread->wait();
    m_thread->deleteLater();
    m_thread = nullptr;
}

void SmartSpeedController::cancelAndWait()
{
    const bool notify = m_running;
    ++m_generation;
    if (m_cancel)
        m_cancel->store(true);
    if (m_thread) {
        QThread *thread = m_thread;
        m_thread = nullptr;
        thread->quit();
        thread->wait();
        thread->deleteLater();
    }
    setRunning(false);
    if (notify) {
        setStatus(QStringLiteral("已取消智能变速。"));
        emit finished(false);
    }
}

void SmartSpeedController::handleCompleted(quint64 generation,
                                            const SmartSpeedTarget &target,
                                            const MotionAnalysisResult &result)
{
    if (generation != m_generation)
        return;
    setRunning(false);
    bool ok = false;
    if (result.canceled) {
        setStatus(QStringLiteral("已取消智能变速。"));
    } else if (!result.error.isEmpty() || result.segments.isEmpty()) {
        setStatus(result.error.isEmpty()
                      ? QStringLiteral("运动分析没有生成有效区段。")
                      : result.error);
    } else {
        QString error;
        ok = m_editor.applySmartSpeed(target, result.segments, &error);
        if (ok) {
            setProgress(100);
            setStatus(QStringLiteral("已生成 %1 个变速区段，可逐段调整。")
                          .arg(result.segments.size()));
            emit applied(target.clipId);
        } else {
            setStatus(error);
        }
    }
    emit finished(ok);
}

void SmartSpeedController::setRunning(bool running)
{
    if (m_running == running)
        return;
    m_running = running;
    emit runningChanged();
}

void SmartSpeedController::setProgress(int progress)
{
    progress = qBound(0, progress, 100);
    if (m_progress == progress)
        return;
    m_progress = progress;
    emit progressChanged();
}

void SmartSpeedController::setStatus(const QString &status)
{
    if (m_statusText == status)
        return;
    m_statusText = status;
    emit statusChanged();
}

} // namespace VideoEditor

#include "SmartSpeedController.moc"
