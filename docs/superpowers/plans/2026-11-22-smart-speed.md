# Smart Segmented Speed Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add configurable, local motion-based 0.5x/2x smart speed that produces ordinary editable clips with one-step undo and identical preview/export behavior.

**Architecture:** A pure luma-frame classifier produces source-time `SpeedSegment` values; an FFmpeg worker supplies downscaled frames without D3D11. `TimelineEditor` atomically replaces the original linked clip group after revalidating an immutable snapshot. A Qt controller owns the worker lifecycle, while the existing preview/export pipelines consume the resulting clips unchanged.

**Tech Stack:** C++20, Qt 6.8 (Core/Quick/Test), FFmpeg 7.1 LGPL (`avformat`, `avcodec`, `avutil`, `swscale`), GoogleTest, CMake/CTest on Windows x64.

**Spec:** `docs/superpowers/specs/2026-11-22-smart-speed-design.md`

## Global Constraints

- Use integer `speedMilli` (250–4000) and `int64_t` microseconds; never accumulate floating-point timeline positions.
- Use existing LGPL FFmpeg libraries only. Do not add OpenCV, ONNX Runtime, network access, GPL-linked code, or new runtime dependencies.
- Source media is read-only. Analysis uses an independent decoder and never touches preview decoders, D3D11 devices, or render resources.
- Do not change `Project::kSchemaVersion`; generated ordinary clips are the persisted representation.
- Smart speed creates one undo command named `智能变速`; every rejection leaves both project and undo index unchanged.
- Generated clips set `preservePitch=false`; linked audio and video must have identical source ranges, timeline starts, and speeds.
- Do not ripple-move unrelated clips or subtitles. Do not support clips carrying M4 removal layers in this version.
- No speed ramps, optical-flow interpolation, semantic detection, or automatic re-analysis of neighboring clips.
- User-facing strings are Simplified Chinese UTF-8; identifiers, comments, and logs are English.
- Analysis and cancellation run off the GUI thread. Destruction and project replacement must cancel and join the worker before teardown continues.
- Keep the existing Windows/D3D11 preview and export paths unchanged. Pure classifier tests must run without D3D11.

## Review Focus

- **VFR or non-zero-source inputs:** timestamps must remain source-relative and segments must cover the requested half-open range without gaps; Task 2 adds VFR and trimmed-range decode tests.
- **Odd geometry and padded FFmpeg linesizes:** conversion must honor strides and cap the longest edge at 160; Task 2 adds a 321×181 padded YUV444P conversion test.
- **A linked audio member changes while video analysis runs:** completion must not overwrite that edit; Tasks 3 and 4 add whole-group stale-snapshot rejection tests.
- **Cancel/destruction races with queued progress:** no callback may outlive the controller and repeated start must not create a second worker; Task 4 adds cancellation, project-replacement, and scoped-destruction tests.
- **Volume/fade discontinuities at generated cuts:** boundary gain must be duplicated in the correct local times and only outer fades survive; Task 3 checks exact keyframes and Task 6 checks exported A/V duration.

---

## File Structure

- `src/core/Timeline.h/.cpp`: `SpeedSegment` and keyframe-only volume interpolation shared with audio mixing.
- `src/core/TimelineEditor.h/.cpp`: immutable smart-speed target snapshot, full validation, atomic linked-group replacement.
- `src/media/analysis/MotionClassifier.h/.cpp`: luma block scoring, threshold/hysteresis, deterministic short-segment merging.
- `src/media/analysis/LumaFrameConverter.h/.cpp`: bounded FFmpeg AVFrame-to-gray conversion with correct strides.
- `src/media/analysis/SmartSpeedAnalyzer.h/.cpp`: sequential decode, seek, sampling, progress, cancellation, and classifier invocation.
- `src/ui/SmartSpeedController.h/.cpp`: QML parameters/state plus worker ownership and stale-result handling.
- `src/app/AppController.h/.cpp`: owns and exposes `App.smartSpeed`; connects successful application to timeline selection.
- `src/app/InspectorPanel.qml`: parameter controls, progress, start/cancel, and inline status.
- `tests/core/TimelineEditorTest.cpp` and `TimelineTest.cpp`: exact edit, undo, persistence, and interpolation tests.
- `tests/media/MotionClassifierTest.cpp`, `LumaFrameConverterTest.cpp`, `SmartSpeedAnalyzerTest.cpp`: pure and FFmpeg analysis tests.
- `tests/ui/SmartSpeedControllerTest.cpp`: asynchronous lifecycle tests with injected analyzers.
- `tests/app/TimelineQmlTest.cpp`: real QML control and completion/cancel paths.
- `tests/media/SmartSpeedExportTest.cpp`: preview/export parity and A/V timing acceptance.
- `tools/generate_fixtures.ps1`, `tests/fixtures/motion8s.mp4`: reproducible 4-second static + 4-second moving source.
- `README.md`: user-facing behavior and remaining limits.

### Task 1: Pure Motion Classification and Segment Building

**Files:**
- Modify: `src/core/Timeline.h`
- Create: `src/media/analysis/MotionClassifier.h`
- Create: `src/media/analysis/MotionClassifier.cpp`
- Create: `tests/media/MotionClassifierTest.cpp`
- Modify: `src/media/CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Produces: `VideoEditor::SpeedSegment`, `LumaFrame`, `MotionSample`, `MotionAnalysisParams`, `MotionAnalysisResult`.
- Produces: `MotionClassifier::classify(...)`, `buildSpeedSegments(...)`, and `validateMotionAnalysisParams(...)` for Tasks 2 and 4.

- [ ] **Step 1: Add the public types and a compiling stub**

Add to `Timeline.h`:

```cpp
struct SpeedSegment {
    int64_t sourceInUs = 0;
    int64_t sourceOutUs = 0; // exclusive
    int speedMilli = kDefaultSpeedMilli;
    bool operator==(const SpeedSegment &) const = default;
};
```

Define the analysis API:

```cpp
struct LumaFrame {
    int width = 0;
    int height = 0;
    int stride = 0;
    int64_t ptsUs = 0;
    std::vector<uint8_t> pixels;
};

struct MotionSample { int64_t ptsUs = 0; double score = 0.0; };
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
    bool ok() const { return !canceled && error.isEmpty() && !segments.isEmpty(); }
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
```

Initially return a Chinese `error` from classification/building so the new tests compile and fail by assertion. Register the sources in `videoeditor_media` and `media_tests`.

- [ ] **Step 2: Write failing classifier and segment tests**

Use a deterministic textured 96×96 image and shift it by known integer pixels. Include these tests:

```cpp
TEST(MotionClassifier, StaticThenTranslationBecomesFastThenSlow)
{
    QList<LumaFrame> frames;
    for (int i = 0; i <= 80; ++i) {
        const int dx = i < 40 ? 0 : (i - 39) * 2;
        frames.append(texturedFrame(96, 96, dx, i * 100'000));
    }
    const auto result = MotionClassifier().classify(
        frames, 0, 8'000'000, MotionAnalysisParams{});
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    ASSERT_EQ(result.segments.size(), 2);
    EXPECT_EQ(result.segments[0].speedMilli, 2000);
    EXPECT_EQ(result.segments[1].speedMilli, 500);
    EXPECT_NEAR(result.segments[0].sourceOutUs, 4'000'000, 200'000);
}

TEST(MotionSegments, ExactCoverageAndDeterministicShortMerge)
{
    const QList<MotionSample> samples{
        {0, 0.0}, {1'000'000, 0.0}, {2'000'000, 1.0},
        {3'000'000, 0.0}, {5'000'000, 0.0}};
    MotionAnalysisParams params;
    params.minSegmentUs = 1'500'000;
    const auto result = buildSpeedSegments(
        samples, 0, 5'000'000, params);
    ASSERT_TRUE(result.ok()) << result.error.toStdString();
    // The isolated one-second motion island merges into the longer still span.
    ASSERT_EQ(result.segments.size(), 1);
    EXPECT_EQ(result.segments[0], (SpeedSegment{0, 5'000'000, 2000}));
}
```

Also add cases for global brightness changes remaining still, sensitivity thresholds being monotonic, hysteresis, edge-short merging, a sub-minimum whole clip choosing still on a tie, cancellation, invalid parameters, mismatched frame geometry, and malformed/empty sample ranges.

- [ ] **Step 3: Run the tests and verify the stub fails**

Run:

```bash
cmake --build --preset windows-x64-release --target media_tests
ctest --preset windows-x64-release -R "MotionClassifier|MotionSegments" --output-on-failure
```

Expected: tests fail with the stub's non-empty `error`, not with build or test-discovery errors.

- [ ] **Step 4: Implement scoring, thresholds, and deterministic merging**

For each 8×8 textured block (variance at least 64), perform integer full search over `dx,dy ∈ [-4,4]`, minimizing SAD. Use the 75th percentile of block displacement as the primary score:

```cpp
const double displacementScore = percentile(displacements, 0.75) / 4.0;
const double differenceScore = meanAbsoluteLumaDifference / 64.0;
const double score = qBound(0.0, displacementScore
                                      + 0.25 * differenceScore * movingBlockFraction,
                              1.0);
```

A global brightness change has zero matched displacement and zero moving-block fraction, so it does not become motion by itself. Use three-sample median filtering and enter thresholds `{0.90, 0.70, 0.50, 0.30, 0.15}` for sensitivity 1–5; each exit threshold is 65% of its enter threshold. Check `isCanceled()` per decoded sample and per block row.

Build raw spans in source time, then repeatedly absorb spans shorter than `minSegmentUs`: same-class neighbors first, otherwise the longer source-duration neighbor, preceding neighbor on a tie. Force exact `sourceInUs`/`sourceOutUs` endpoints and emit only the two requested speeds. Return separate Chinese messages for empty media, invalid parameters, malformed frames, and cancellation.

- [ ] **Step 5: Run pure tests and verify no graphics dependency**

Run the Step 3 commands. Expected: all `MotionClassifier` and `MotionSegments` tests pass without a D3D11 skip or device creation.

- [ ] **Step 6: Commit the independently testable classifier**

```bash
git add src/core/Timeline.h src/media/analysis/MotionClassifier.* src/media/CMakeLists.txt tests/media/MotionClassifierTest.cpp tests/CMakeLists.txt
git commit -m "feat(analysis): classify motion into smart speed segments" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

### Task 2: FFmpeg Luma Decode and Real-Media Analysis

**Files:**
- Create: `src/media/analysis/LumaFrameConverter.h`
- Create: `src/media/analysis/LumaFrameConverter.cpp`
- Create: `src/media/analysis/SmartSpeedAnalyzer.h`
- Create: `src/media/analysis/SmartSpeedAnalyzer.cpp`
- Create: `tests/media/LumaFrameConverterTest.cpp`
- Create: `tests/media/SmartSpeedAnalyzerTest.cpp`
- Modify: `src/media/CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`
- Modify: `tools/generate_fixtures.ps1`
- Create: `tests/fixtures/motion8s.mp4`

**Interfaces:**
- Consumes: Task 1 `LumaFrame`, `MotionAnalysisParams`, `MotionAnalysisResult`, and `MotionClassifier`.
- Produces: `convertToLumaFrame(...)` and `SmartSpeedAnalyzer::analyze(...)` for Task 4.

- [ ] **Step 1: Define the conversion/analyzer interfaces and failing tests**

```cpp
bool convertToLumaFrame(const AVFrame *input, int maxEdge,
                        LumaFrame *output, QString *error);

class SmartSpeedAnalyzer {
public:
    MotionAnalysisResult analyze(
        const QString &path, int64_t sourceInUs, int64_t sourceOutUs,
        const MotionAnalysisParams &params,
        const std::function<bool()> &isCanceled = {},
        const std::function<void(int)> &onProgress = {}) const;
};
```

Add a test that allocates a 321×181 `AV_PIX_FMT_YUV444P` frame with deliberately padded `linesize`, writes different Y samples on either side of the padding, and verifies tightly packed 160×90 output with the expected source samples. Add analyzer tests for `motion8s.mp4`, trimmed `[4s,8s)`, `vfr.mp4`, corrupt input, empty ranges, source-relative PTS, progress monotonicity, and cancellation from `onProgress`.

- [ ] **Step 2: Add and generate the reproducible eight-second fixture**

Append this generation rule to `tools/generate_fixtures.ps1`:

```powershell
& $ffmpeg -y -hide_banner -loglevel error `
  -f lavfi -i "color=c=0x808080:size=320x240:rate=30:duration=4" `
  -f lavfi -i "testsrc2=size=320x240:rate=30:duration=4" `
  -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=8" `
  -filter_complex "[0:v][1:v]concat=n=2:v=1:a=0,format=yuv420p[v]" `
  -map "[v]" -map 2:a -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest `
  (Join-Path $out "motion8s.mp4")
if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed while generating motion8s.mp4" }
```

Run only that command with the documented GPL FFmpeg CLI so existing binary fixtures are not regenerated. The resulting file must contain 8 seconds of H.264 video and AAC audio.

- [ ] **Step 3: Verify the new tests fail before implementation**

Run:

```bash
cmake --build --preset windows-x64-release --target media_tests
ctest --preset windows-x64-release -R "LumaFrameConverter|SmartSpeedAnalyzer" --output-on-failure
```

Expected: conversion/analysis assertions fail against stubs; the fixture exists and is not reported missing.

- [ ] **Step 4: Implement stride-safe bounded gray conversion**

Validate `input`, positive dimensions, supported data pointers, `maxEdge >= 16`, and `output`. Compute aspect-preserving integer dimensions with longest edge `min(maxEdge, sourceLongestEdge)`. Allocate tightly packed `width * height` gray storage, then use `sws_getContext`/`sws_scale` with the source's real `data`, `linesize`, and `AVPixelFormat`. Copy `best_effort_timestamp` conversion is the decoder's responsibility; the converter only copies pixels and geometry. Free any replaced `SwsContext` in the analyzer when format or dimensions change.

- [ ] **Step 5: Implement sequential decode, source seek, and 100 ms sampling**

Use an RAII state owning `AVFormatContext`, `AVCodecContext`, `AVPacket`, `AVFrame`, and `SwsContext`. Mirror the packet send/receive drain pattern in `FfmpegSoftwareDecoder.cpp`, but do not instantiate that decoder or a D3D11 context. Seek backward to `sourceInUs`, decode forward past earlier PTS, and stop at `sourceOutUs`.

Convert PTS using:

```cpp
const int64_t ptsUs = av_rescale_q(timestamp, stream->time_base, AV_TIME_BASE_Q);
const int percent = int(qBound<int64_t>(0,
    (ptsUs - sourceInUs) * 100 / qMax<int64_t>(1, sourceOutUs - sourceInUs), 100));
```

Keep one lookahead frame so each 100 ms sample uses the nearest decoded PTS. Always include samples covering the beginning and end of the requested range. Call Task 1 classification only after decode succeeds; report progress 100 only on success. Poll cancellation in packet, frame, sampling, and conversion loops. Cancellation returns `{ {}, true, {} }`; decode failures return Chinese errors and no segments.

- [ ] **Step 6: Run analyzer and regression tests**

Run:

```bash
ctest --preset windows-x64-release -R "LumaFrameConverter|SmartSpeedAnalyzer|MotionClassifier|MotionSegments" --output-on-failure
```

Expected: static→moving classification crosses at 4.0 ±0.3 seconds; trimmed `[4s,8s)` yields only motion-speed coverage; VFR output is continuous; cancellation returns promptly without `ok()`.

- [ ] **Step 7: Commit media analysis**

```bash
git add src/media/analysis/LumaFrameConverter.* src/media/analysis/SmartSpeedAnalyzer.* src/media/CMakeLists.txt tests/media/LumaFrameConverterTest.cpp tests/media/SmartSpeedAnalyzerTest.cpp tests/CMakeLists.txt tools/generate_fixtures.ps1 tests/fixtures/motion8s.mp4
git commit -m "feat(analysis): decode local video for smart speed" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

### Task 3: Atomic Smart-Speed Timeline Replacement

**Files:**
- Modify: `src/core/Timeline.h`
- Modify: `src/core/Timeline.cpp`
- Modify: `src/core/TimelineEditor.h`
- Modify: `src/core/TimelineEditor.cpp`
- Modify: `src/media/audio/TimelineMixer.cpp`
- Modify: `tests/core/TimelineTest.cpp`
- Modify: `tests/core/TimelineEditorTest.cpp`
- Modify: `tests/media/AudioMixTest.cpp`

**Interfaces:**
- Consumes: Task 1 `SpeedSegment`.
- Produces: `SmartSpeedTarget`, `TimelineEditor::smartSpeedTarget(...)`, and `TimelineEditor::applySmartSpeed(...)` for Task 4.
- Produces: `keyframeVolumeMilliAt(...)`, also used by `TimelineMixer`, to keep cut interpolation identical to playback.

- [ ] **Step 1: Add the snapshot/apply API and shared keyframe interpolation**

In `TimelineEditor.h`:

```cpp
struct SmartSpeedTarget {
    QString trackId;
    QString clipId;
    QString assetPath;
    QList<ClipLocator> group;
    QList<Clip> originalClips; // same order as group
    QStringList assetPaths;    // same order as group
};

std::optional<SmartSpeedTarget> smartSpeedTarget(
    const QString &trackId, const QString &clipId, QString *error = nullptr) const;
bool applySmartSpeed(const SmartSpeedTarget &target,
                     const QList<SpeedSegment> &segments,
                     QString *error = nullptr);
```

In `Timeline.h/.cpp` add:

```cpp
// Multiplicative keyframe gain; 1000 when no keyframes exist.
int keyframeVolumeMilliAt(const Clip &clip, int64_t localTimeUs);
```

Use half-up integer interpolation. Change `TimelineMixer::clipGainAt` to multiply by `keyframeVolumeMilliAt(...) / 1000.0f` instead of maintaining a second interpolation implementation.

- [ ] **Step 2: Write failing exact replacement tests**

Build an aligned linked video/audio pair over `[0,8s)` and apply:

```cpp
const QList<SpeedSegment> segments{
    {0, 4'000'000, 2000}, {4'000'000, 8'000'000, 500}};
QString error;
ASSERT_TRUE(editor.applySmartSpeed(target, segments, &error))
    << error.toStdString();
```

Assert video and audio each contain exactly two clips with:
- first output `[0,2s)`, second `[2s,10s)`;
- first original ids/link id preserved, second ids unique, second link id shared only by the second pair;
- source ranges exactly matching the requested segments and `preservePitch == false`;
- unrelated clips and subtitles unchanged;
- one undo index increment, exact project restoration on undo, and exact generated project restoration on redo.

Add a keyframe case with original `{0ms:1000, 4s:2000, 8s:1000}`, `fadeIn=500ms`, `fadeOut=750ms`. Expect first keyframes `{0:1000,2s:2000}`, second `{0:2000,8s:1000}`; only first has fade-in and only last has fade-out. Repeat from original speed 2x to prove speeds are absolute and source-time mapping is used.

- [ ] **Step 3: Write failing rejection and interpolation tests**

Cover locked tracks, mismatched source ranges or starts, changed group membership, changed linked-audio properties, changed asset paths, removal layers, gaps/overlaps/zero lengths, wrong speed values, too-short output, missing clips, and invalid targets. For each, compare the entire `Project` and undo index before/after.

Add direct tests for `keyframeVolumeMilliAt` before first, between, after last, duplicate-time, and empty keyframes; run existing `AudioMixTest` to ensure the mixer refactor is gain-identical.

- [ ] **Step 4: Verify core tests fail before implementation**

Run:

```bash
cmake --build --preset windows-x64-release --target core_tests media_tests
ctest --preset windows-x64-release -R "TimelineEditor.*SmartSpeed|TimelineEditor.*Keyframe|Timeline.*Keyframe|AudioMix" --output-on-failure
```

Expected: new smart-speed assertions fail because validation/application stubs return false; existing tests still compile.

- [ ] **Step 5: Implement validation and atomic construction**

`smartSpeedTarget` must locate a video clip, copy its whole linked group in deterministic locator order, and resolve every asset path. Extract a shared private validator used both at target creation and application. At application, compare current group identity, each complete `Clip`, each path, track locks, source ranges/starts/speeds, and removal ids against the snapshot.

Validate segments before making edits. For each group track, create one `TrackEdit`; replace the original clip at its index with the generated list. Use `unscaleBySpeed` for each duration and accumulate the next start from the previous `timelineEndUs()`. Retain original ids only in segment zero. If linked, allocate one fresh `linkId` per nonzero segment and share it across that segment's group members.

For audio keyframes, map original local times to source times with `scaleBySpeed`; map each cut back to original local time with `unscaleBySpeed`; call `keyframeVolumeMilliAt` at cuts and duplicate the boundary value into both neighboring clips. Clear all fades first, then restore original fade-in on segment zero and fade-out on the final segment. Call `pushEdits(QStringLiteral("智能变速"), edits)` exactly once only after every track validates.

- [ ] **Step 6: Verify core, serializer, and mixer tests**

Run:

```bash
ctest --preset windows-x64-release -R "TimelineEditor|TimelineTest|Timeline\.|ProjectSerializer|AudioMix" --output-on-failure
```

Expected: all smart-speed, existing timeline, undo/redo, serialization, and audio-mix tests pass.

- [ ] **Step 7: Commit atomic timeline editing**

```bash
git add src/core/Timeline.* src/core/TimelineEditor.* src/media/audio/TimelineMixer.cpp tests/core/TimelineTest.cpp tests/core/TimelineEditorTest.cpp tests/media/AudioMixTest.cpp
git commit -m "feat(timeline): apply smart speed as one undoable edit" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

### Task 4: Background Smart-Speed Controller

**Files:**
- Create: `src/ui/SmartSpeedController.h`
- Create: `src/ui/SmartSpeedController.cpp`
- Create: `tests/ui/SmartSpeedControllerTest.cpp`
- Modify: `src/ui/CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2 `SmartSpeedAnalyzer::analyze(...)`; Task 3 target/apply API.
- Produces: QML-facing parameters, `start`, `cancel`, state properties, `applied`, and `finished`; Task 5 exposes this as `App.smartSpeed`.

- [ ] **Step 1: Define QML API and analyzer injection**

```cpp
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
};
```

Defaults are 500, 2000, sensitivity 3, and 1000 ms. Setters retain values so `start` can reject out-of-range direct QML input using Task 1 validation.

- [ ] **Step 2: Write failing success, stale-result, and single-worker tests**

Use a real `ProjectDocument` with an aligned linked pair and an injected analyzer returning two segments. Verify queued progress, one `applied(target.clipId)`, `finished(true)`, two generated pairs, and `running` returning false.

For stale rejection, block the injected analyzer on a mutex/wait condition, change a linked audio clip's volume on the GUI thread, then release the analyzer. Expect `finished(false)`, a Chinese stale-result status, unchanged edit, and no new undo command. Also test invalid parameters, immediate target rejection, a second `start` while running, unrelated-project edits being allowed, and empty/error analyzer results.

- [ ] **Step 3: Write failing cancellation and teardown tests**

Inject an analyzer that emits progress then loops until its cancellation callback returns true. Cover:
- `cancel()` produces `finished(false)`, no edit, and no late progress after completion;
- `ProjectDocument::projectReplaced` cancels and joins;
- destroying a running controller joins before returning;
- progress/results from an older generation cannot change a later idle state;
- production `SmartSpeedAnalyzer` is used when no test function is injected.

Use `QTRY_VERIFY`/`QSignalSpy`, never fixed sleeps, to wait for queued state.

- [ ] **Step 4: Build and verify controller tests fail**

Run:

```bash
cmake --build --preset windows-x64-release --target ui_tests
ctest --preset windows-x64-release -R "SmartSpeedController" --output-on-failure
```

Expected: new tests fail against an idle stub; test executable discovers all cases.

- [ ] **Step 5: Implement the worker and queued state machine**

Keep a private `SmartSpeedWorker` QObject in `SmartSpeedController.cpp`. It owns only copied target/params/analyzer and a `shared_ptr<std::atomic_bool>` cancellation flag. Its `run()` calls the analyzer and emits `progress(int)` and `completed(MotionAnalysisResult)`. Add `Q_DECLARE_METATYPE(VideoEditor::MotionAnalysisResult)` after the type declaration and call `qRegisterMetaType<MotionAnalysisResult>()` in the controller constructor so queued delivery cannot drop the result.

The controller creates one `QThread` per accepted run, moves the worker to it, and uses queued connections. `cancel()` sets the atomic flag; `cancelAndWait()` sets it, requests thread quit, and waits. Worker completion exits its thread and schedules worker deletion. Guard every completion with a monotonically increasing generation id. On success, call `applySmartSpeed` on the GUI thread and emit `applied(target.clipId)` only when it returns true.

Connect `projectReplaced` to `cancelAndWait`. The destructor calls the same join before member destruction. No worker receives a `ProjectDocument*` or `TimelineEditor*`.

- [ ] **Step 6: Run controller plus core/media regressions**

Run:

```bash
ctest --preset windows-x64-release -R "SmartSpeedController|TimelineEditor.*SmartSpeed|SmartSpeedAnalyzer" --output-on-failure
```

Expected: all pass; no stale write, duplicate worker, or queued metatype warnings.

- [ ] **Step 7: Commit background controller**

```bash
git add src/ui/SmartSpeedController.* src/ui/CMakeLists.txt tests/ui/SmartSpeedControllerTest.cpp tests/CMakeLists.txt
git commit -m "feat(ui): run smart speed analysis in background" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

### Task 5: Inspector Controls and Application Wiring

**Files:**
- Modify: `src/app/AppController.h`
- Modify: `src/app/AppController.cpp`
- Modify: `src/app/InspectorPanel.qml`
- Modify: `tests/app/TimelineQmlTest.cpp`
- Modify: `tests/app/AppControllerTest.cpp`

**Interfaces:**
- Consumes: Task 4 `SmartSpeedController` API.
- Produces: `AppController::smartSpeed()` / `App.smartSpeed` and QML object names `smart-speed-toggle`, `smart-speed-motion`, `smart-speed-nonmotion`, `smart-speed-sensitivity`, `smart-speed-minimum`, `smart-speed-start`, `smart-speed-cancel`, `smart-speed-progress`, `smart-speed-status`.

- [ ] **Step 1: Write failing application ownership and QML tests**

Assert `AppController::smartSpeed()` is non-null and remains the same pointer. In `TimelineQmlTest`, load the real `Main.qml`, inject two source segments through `controller.smartSpeed()->setAnalyzerForTest`, and verify:
- default motion/non-motion/sensitivity/minimum controls display 0.5x, 2x, 3, and 1 second;
- clicking `smart-speed-start` starts analysis and `smart-speed-cancel` is visible while running;
- successful completion selects the retained first clip and creates one undo step;
- clicking undo in the window restores the original pair;
- a blocked analyzer plus `smart-speed-cancel` returns the controls to idle without changing the project;
- invalid speed input shows an inline Chinese error and does not start.

Reuse `findItem`, `clickItem`, `QSignalSpy`, and `QTRY_VERIFY`; do not add sleeps for worker completion.

- [ ] **Step 2: Verify the new UI tests fail**

Run:

```bash
cmake --build --preset windows-x64-release --target app_tests app_qml_tests
ctest --preset windows-x64-release -R "AppController.*SmartSpeed|TimelineQml" --output-on-failure
```

Expected: compilation or QML lookup fails specifically because `smartSpeed` and its controls do not yet exist.

- [ ] **Step 3: Add application ownership and selection wiring**

Add a `Q_PROPERTY(SmartSpeedController *smartSpeed READ smartSpeed CONSTANT)`, a `std::unique_ptr<SmartSpeedController>` member, and a getter. Construct it after `m_timeline`. Connect `applied(QString)` to `m_timeline->selectClip(clipId)`. Reset it at the start of `AppController::~AppController()` so worker teardown precedes preview/audio/document teardown. Expose it through the existing `App` context object; do not add a second global context property.

- [ ] **Step 4: Implement compact inspector controls**

Add an expandable section beneath the existing fixed-speed row. Use editable speed combo boxes with the same parsing/range rules as the existing speed control, a 1–5 sensitivity `SpinBox`, and a 500–5000 ms minimum `SpinBox` with 500 ms steps and second-based display text. Bind values to `App.smartSpeed` without overwriting a field while it has focus.

The start button calls:

```qml
App.smartSpeed.start(Timeline.selectedClipId)
```

Disable it while running or when no video clip is selected. Show `ProgressBar { from: 0; to: 100; value: App.smartSpeed.progress }` and a cancel button while running. Show `statusText` as wrapping inline text. Do not add modal dialogs, schema state, or controls to the primary toolbar.

- [ ] **Step 5: Run QML and application tests**

Run the Step 2 commands. Expected: new and existing `TimelineQml` cases pass, with no undefined `App.smartSpeed` errors in application startup or other QML suites.

- [ ] **Step 6: Commit the complete user workflow**

```bash
git add src/app/AppController.* src/app/InspectorPanel.qml tests/app/TimelineQmlTest.cpp tests/app/AppControllerTest.cpp
git commit -m "feat(ui): expose configurable smart speed in inspector" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

### Task 6: Preview/Export Acceptance and Documentation

**Files:**
- Modify: `tests/media/ExportTestProject.h`
- Create: `tests/media/SmartSpeedExportTest.cpp`
- Modify: `tests/CMakeLists.txt`
- Modify: `README.md`

**Interfaces:**
- Consumes: Tasks 1–5 and existing `OfflineFrameRenderer`, `TimelineEvaluator`, `ExportPipeline`, and `ExportValidation`.
- Produces: end-to-end acceptance over the real eight-second fixture and updated user documentation.

- [ ] **Step 1: Declare the export project helper and add a failing stub**

Declare `makeSmartSpeedExportProject(fixtureDir)` in `ExportTestProject.h`; initially return an empty `Project` so the acceptance test compiles and fails by assertion. The completed helper will probe `motion8s.mp4` as `v1` and `bgm.m4a` as `a1`, use 320×180p30, and add linked `vc1`/`ac1` clips covering exactly `[0,8s)` with the same `linkId`. The test must assert both probes and audio/video presence rather than skipping missing media.

- [ ] **Step 2: Write the failing end-to-end acceptance test**

Analyze the real fixture with default parameters and apply the result through `TimelineEditor`. Require two or more segments, a fast span before a slow span, and total timeline duration between 9.5 and 10.5 seconds. Assert every generated clip has `preservePitch=false` and linked A/V boundaries match exactly.

Render reference frames with `OfflineFrameRenderer` at one timestamp inside each speed class. Export with software MPEG-4 Part 2 at 320×180p30 using `runExportForTest`, then decode the corresponding output frames with `decodeFrameRgba`. Require full-resolution RGB PSNR ≥25 dB, exported packet count equal to `microsToFrames(TimelineEvaluator(project).durationUs(), fps)`, and audio/video duration difference ≤ one 30 fps frame. These assertions prove preview/export source mapping and natural-speed A/V timing rather than merely checking that a file exists.

- [ ] **Step 3: Verify the acceptance test fails against the empty-project stub**

Run:

```bash
cmake --build --preset windows-x64-release --target export_tests
ctest --preset windows-x64-release -R "SmartSpeedExport" --output-on-failure -L gpu
```

Expected: the test fails on the empty helper's missing probed assets, before analysis or export. Do not skip for lack of an NVIDIA/AMD/Intel encoder; MPEG-4 Part 2 is the always-available software path. A missing D3D11 device may use the established explicit `GTEST_SKIP` for the render comparison.

- [ ] **Step 4: Implement the real export project helper and run acceptance**

Replace the stub with the aligned probed project described in Step 1, then run the Step 3 commands. Expected: export validation succeeds, packet count follows the computed roughly ten-second timeline, both parity samples meet 25 dB, and A/V difference is ≤33,334 µs.

- [ ] **Step 5: Update the user documentation**

In `README.md` §变速, document the four controls/defaults, local motion-only analysis, automatic clip splitting, one-step undo, natural pitch, background cancellation, preview/export consistency, no ripple, and the M4-removal rejection. In known limitations, retain “no speed curve/optical-flow interpolation” but clarify that smart speed is implemented as multiple fixed-speed clips. Document the `motion8s.mp4` fixture and the `SmartSpeedExport` test.

- [ ] **Step 6: Run the full verification suite**

Run:

```bash
cmake --build --preset windows-x64-release
ctest --preset windows-x64-release --output-on-failure
```

Expected: all tests pass. If a hardware-only test skips, report the skip explicitly. Run these focused checks as evidence even if the broader suite has unrelated failures:

```bash
ctest --preset windows-x64-release -R "MotionClassifier|MotionSegments|SmartSpeedAnalyzer|SmartSpeedController|TimelineQml|SmartSpeedExport" --output-on-failure
```

- [ ] **Step 7: Commit acceptance coverage and documentation**

```bash
git add tests/media/ExportTestProject.h tests/media/SmartSpeedExportTest.cpp tests/CMakeLists.txt README.md
git commit -m "test(export): verify smart speed preview and export parity" -m "Co-Authored-By: Claude Code <noreply@anthropic.com>"
```
