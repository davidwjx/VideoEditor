#pragma once

#include <atomic>
#include <functional>
#include <memory>

#include <QObject>
#include <QString>

#include "MotionClassifier.h"
#include "ProjectDocument.h"
#include "TimelineEditor.h"

class QThread;

namespace VideoEditor {

class SmartSpeedController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int motionSpeedMilli READ motionSpeedMilli WRITE setMotionSpeedMilli NOTIFY paramsChanged)
    Q_PROPERTY(int nonMotionSpeedMilli READ nonMotionSpeedMilli WRITE setNonMotionSpeedMilli NOTIFY paramsChanged)
    Q_PROPERTY(int sensitivity READ sensitivity WRITE setSensitivity NOTIFY paramsChanged)
    Q_PROPERTY(int minSegmentMs READ minSegmentMs WRITE setMinSegmentMs NOTIFY paramsChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString targetClipId READ targetClipId NOTIFY targetChanged)

public:
    explicit SmartSpeedController(ProjectDocument &document, QObject *parent = nullptr);
    ~SmartSpeedController() override;

    int motionSpeedMilli() const { return m_motionSpeedMilli; }
    int nonMotionSpeedMilli() const { return m_nonMotionSpeedMilli; }
    int sensitivity() const { return m_sensitivity; }
    int minSegmentMs() const { return m_minSegmentMs; }
    bool running() const { return m_running; }
    int progress() const { return m_progress; }
    QString statusText() const { return m_statusText; }
    QString targetClipId() const { return m_targetClipId; }

    void setMotionSpeedMilli(int value);
    void setNonMotionSpeedMilli(int value);
    void setSensitivity(int value);
    void setMinSegmentMs(int value);

    Q_INVOKABLE bool start(const QString &clipId);
    Q_INVOKABLE void cancel();

    using AnalyzeFn = std::function<MotionAnalysisResult(
        const QString &, int64_t, int64_t, const MotionAnalysisParams &,
        const std::function<bool()> &, const std::function<void(int)> &)>;
    void setAnalyzerForTest(AnalyzeFn analyzer); // only while idle

signals:
    void paramsChanged();
    void runningChanged();
    void progressChanged();
    void statusChanged();
    void targetChanged();
    void applied(QString firstClipId);
    void finished(bool ok);

private:
    MotionAnalysisParams parameters() const;
    void setRunning(bool running);
    void setProgress(int progress);
    void setStatus(const QString &status);
    void reapFinishedThread();
    void cancelAndWait();
    void handleCompleted(quint64 generation, const SmartSpeedTarget &target,
                         const MotionAnalysisResult &result);

    ProjectDocument &m_document;
    TimelineEditor m_editor;
    AnalyzeFn m_analyzer;
    int m_motionSpeedMilli = 500;
    int m_nonMotionSpeedMilli = 2000;
    int m_sensitivity = 3;
    int m_minSegmentMs = 1000;
    bool m_running = false;
    int m_progress = 0;
    QString m_statusText;
    QString m_targetClipId;
    QThread *m_thread = nullptr;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
};

} // namespace VideoEditor
