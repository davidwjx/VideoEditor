import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Selected-clip inspector. The first screen shows only the common controls
// ("基础"); keyframes, pan and preserve-pitch live behind an explicit "高级"
// disclosure. Nothing was removed from the controller: every professional
// parameter is still reachable here.
ColumnLayout {
    id: inspector
    objectName: "inspector-panel"
    spacing: 5

    property bool advancedOpen: false
    property bool smartSpeedOpen: false

    readonly property var clip: Timeline.selectedClip
    readonly property var speedValues: [250, 500, 1000, 1500, 2000, 4000]
    readonly property var presetSpeedLabels: ["0.25x", "0.5x", "1x", "1.5x",
                                              "2x", "4x"]
    // A custom speed gets its own row so the combo never displays a wrong
    // preset (previously any non-preset value showed as 1x).
    readonly property var speedModel: {
        const labels = presetSpeedLabels.slice()
        const actual = clipField("speedMilli", 1000)
        if (speedIndexFor(actual) < 0)
            labels.push("自定义 " + formatSpeed(actual))
        return labels
    }

    function hasClip() {
        return Timeline.selectedClipId !== ""
    }

    function clipField(name, fallback) {
        const map = Timeline.selectedClip
        const value = map ? map[name] : undefined
        return value === undefined ? fallback : value
    }

    function speedIndexFor(milli) {
        const speeds = [250, 500, 1000, 1500, 2000, 4000]
        return speeds.indexOf(milli) // -1 keeps a custom speed visible
    }

    function formatSpeed(milli) {
        const value = milli / 1000
        return (Math.round(value * 100) / 100) + "x"
    }

    function currentSpeedMilli() {
        // Use the clip's actual speed so toggling preserve-pitch does not
        // silently reset a custom value to 1x.
        return clipField("speedMilli", 1000)
    }

    function isAudioClip() {
        return clipField("hasAudioControls", false) === true
    }

    function commitFadeIn(seconds) {
        if (hasClip())
            Timeline.setClipFadeIn(Timeline.selectedClipId,
                                   Math.round(seconds * 1e6))
    }

    function commitFadeOut(seconds) {
        if (hasClip())
            Timeline.setClipFadeOut(Timeline.selectedClipId,
                                    Math.round(seconds * 1e6))
    }

    // The controller stores keyframe time relative to the clip start, while
    // the playhead is a timeline-global position.
    function addKeyframeAtPlayhead() {
        if (!hasClip())
            return
        const startUs = clipField("startUs", 0)
        Timeline.addVolumeKeyframe(clipField("trackId", ""),
                                   Timeline.selectedClipId,
                                   Math.round(Timeline.positionUs - startUs),
                                   clipField("volumeMilli", 1000))
    }

    function removeKeyframe(index) {
        if (!hasClip())
            return
        Timeline.removeVolumeKeyframe(clipField("trackId", ""),
                                      Timeline.selectedClipId, index)
    }

    Label {
        text: "片段属性"
        font.bold: true
        color: "#dddddd"
    }
    Label {
        text: inspector.hasClip()
              ? (inspector.isAudioClip() ? "音频片段" : "视频片段")
              : "未选择片段"
        color: "#999999"
    }
    // Video clips have no audible volume/fades of their own; the linked A-track
    // half owns them. Say so instead of showing disabled sliders with no hint.
    Label {
        objectName: "inspector-audio-hint"
        visible: inspector.hasClip() && !inspector.isAudioClip()
        text: "音量、淡入淡出等音频参数在链接的 A 轨片段上调整。"
        color: "#9a9a9a"
        wrapMode: Text.WordWrap
        font.pixelSize: 11
        Layout.fillWidth: true
    }

    // ------------------------------------------------------------------
    // 基础
    // ------------------------------------------------------------------
    Label {
        text: "基础"
        font.bold: true
        color: "#cfcfcf"
        Layout.topMargin: 2
    }

    RowLayout {
        Layout.fillWidth: true
        Label { text: "变速"; color: "#cccccc" }
        ComboBox {
            id: speedBox
            objectName: "inspector-speed"
            Layout.fillWidth: true
            editable: true
            model: inspector.speedModel
            enabled: inspector.hasClip()
            onActivated: {
                if (index < inspector.speedValues.length) {
                    Timeline.setClipSpeed(Timeline.selectedClipId,
                                          inspector.speedValues[index],
                                          preservePitch.checked)
                }
            }
            // Free-form entry keeps non-preset speeds editable instead of
            // displaying 1x for them.
            onAccepted: {
                const parsed = parseFloat(editText)
                if (inspector.hasClip() && isFinite(parsed)
                    && parsed >= 0.25 && parsed <= 4) {
                    Timeline.setClipSpeed(Timeline.selectedClipId,
                                          Math.round(parsed * 1000),
                                          preservePitch.checked)
                } else {
                    editText = inspector.formatSpeed(
                                   inspector.clipField("speedMilli", 1000))
                }
            }
        }
        Binding {
            target: speedBox
            property: "currentIndex"
            value: {
                const index = inspector.speedIndexFor(
                                  inspector.clipField("speedMilli", 1000))
                return index < 0 ? speedBox.model.length - 1 : index
            }
            when: !speedBox.pressed && !speedBox.activeFocus
        }
    }

    Button {
        id: smartSpeedToggle
        objectName: "smart-speed-toggle"
        visible: inspector.hasClip() && !inspector.isAudioClip()
        checkable: true
        text: checked ? "智能变速 ▾" : "智能变速 ▸"
        onClicked: inspector.smartSpeedOpen = checked
        ToolTip.visible: hovered
        ToolTip.text: "按画面运动自动拆分为不同倍速的片段"
    }

    ColumnLayout {
        id: smartSpeedPanel
        visible: inspector.smartSpeedOpen && inspector.hasClip()
                 && !inspector.isAudioClip()
        Layout.fillWidth: true
        spacing: 5

        GridLayout {
            columns: 2
            Layout.fillWidth: true
            columnSpacing: 8
            rowSpacing: 4

            Label { text: "运动区"; color: "#cccccc" }
            ComboBox {
                id: smartMotion
                objectName: "smart-speed-motion"
                Layout.fillWidth: true
                editable: true
                enabled: !App.smartSpeed.running
                model: ["0.25x", "0.5x", "0.75x", "1x"]
                onActivated: App.smartSpeed.motionSpeedMilli =
                                 Math.round(parseFloat(model[index]) * 1000)
                onAccepted: {
                    const value = parseFloat(editText)
                    App.smartSpeed.motionSpeedMilli =
                        isFinite(value) ? Math.round(value * 1000) : 0
                }
                Binding {
                    target: smartMotion
                    property: "currentIndex"
                    value: smartMotion.model.indexOf(
                               inspector.formatSpeed(App.smartSpeed.motionSpeedMilli))
                    when: !smartMotion.activeFocus && !smartMotion.pressed
                }
            }

            Label { text: "非运动区"; color: "#cccccc" }
            ComboBox {
                id: smartNonMotion
                objectName: "smart-speed-nonmotion"
                Layout.fillWidth: true
                editable: true
                enabled: !App.smartSpeed.running
                model: ["1x", "1.5x", "2x", "3x", "4x"]
                onActivated: App.smartSpeed.nonMotionSpeedMilli =
                                 Math.round(parseFloat(model[index]) * 1000)
                onAccepted: {
                    const value = parseFloat(editText)
                    App.smartSpeed.nonMotionSpeedMilli =
                        isFinite(value) ? Math.round(value * 1000) : 0
                }
                Binding {
                    target: smartNonMotion
                    property: "currentIndex"
                    value: smartNonMotion.model.indexOf(
                               inspector.formatSpeed(App.smartSpeed.nonMotionSpeedMilli))
                    when: !smartNonMotion.activeFocus && !smartNonMotion.pressed
                }
            }

            Label { text: "运动灵敏度"; color: "#cccccc" }
            SpinBox {
                id: smartSensitivity
                objectName: "smart-speed-sensitivity"
                from: 1
                to: 5
                enabled: !App.smartSpeed.running
                onValueModified: App.smartSpeed.sensitivity = value
                Binding {
                    target: smartSensitivity
                    property: "value"
                    value: App.smartSpeed.sensitivity
                    when: !smartSensitivity.activeFocus
                }
            }

            Label { text: "最短区段"; color: "#cccccc" }
            SpinBox {
                id: smartMinimum
                objectName: "smart-speed-minimum"
                from: 500
                to: 5000
                stepSize: 500
                enabled: !App.smartSpeed.running
                textFromValue: function(value) {
                    return (value / 1000).toFixed(1) + " 秒"
                }
                valueFromText: function(text) {
                    return Math.round(parseFloat(text) * 1000)
                }
                onValueModified: App.smartSpeed.minSegmentMs = value
                Binding {
                    target: smartMinimum
                    property: "value"
                    value: App.smartSpeed.minSegmentMs
                    when: !smartMinimum.activeFocus
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                id: smartSpeedStart
                objectName: "smart-speed-start"
                visible: !App.smartSpeed.running
                enabled: inspector.hasClip() && !inspector.isAudioClip()
                text: "分析并应用"
                highlighted: true
                onClicked: App.smartSpeed.start(Timeline.selectedClipId)
            }
            Button {
                objectName: "smart-speed-cancel"
                visible: App.smartSpeed.running
                text: "取消"
                onClicked: App.smartSpeed.cancel()
            }
        }
        ProgressBar {
            objectName: "smart-speed-progress"
            visible: App.smartSpeed.running
            Layout.fillWidth: true
            from: 0
            to: 100
            value: App.smartSpeed.progress
        }
        Label {
            objectName: "smart-speed-status"
            visible: text.length > 0
            text: App.smartSpeed.statusText
            color: "#a9a9a9"
            wrapMode: Text.WordWrap
            font.pixelSize: 11
            Layout.fillWidth: true
        }
    }

    // Video picture controls.
    Label {
        visible: inspector.hasClip() && !inspector.isAudioClip()
        text: "画面缩放"
        color: "#cccccc"
    }
    Slider {
        id: scale
        objectName: "inspector-scale"
        visible: inspector.hasClip() && !inspector.isAudioClip()
        Layout.fillWidth: true
        from: 10
        to: 400
        enabled: inspector.hasClip() && !inspector.isAudioClip()
        property real pendingValue: 100
        onMoved: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipScale(Timeline.selectedClipId,
                                      Math.round(value * 10))
            }
        }
        onPressedChanged: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipScale(Timeline.selectedClipId,
                                      Math.round(pendingValue * 10))
            }
        }
        Binding {
            target: scale
            property: "value"
            value: inspector.clipField("scaleMilli", 1000) / 10
            when: !scale.pressed
        }
    }

    Label {
        visible: inspector.hasClip() && !inspector.isAudioClip()
        text: "不透明度"
        color: "#cccccc"
    }
    Slider {
        id: opacity
        objectName: "inspector-opacity"
        visible: inspector.hasClip() && !inspector.isAudioClip()
        Layout.fillWidth: true
        from: 0
        to: 100
        enabled: inspector.hasClip() && !inspector.isAudioClip()
        property real pendingValue: 100
        onMoved: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipOpacity(Timeline.selectedClipId,
                                        Math.round(value * 10))
            }
        }
        onPressedChanged: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipOpacity(Timeline.selectedClipId,
                                        Math.round(pendingValue * 10))
            }
        }
        Binding {
            target: opacity
            property: "value"
            value: inspector.clipField("opacityMilli", 1000) / 10
            when: !opacity.pressed
        }
    }

    // AI removal lives with the picture controls; audio clips have no mask.
    RemovalPanel {
        Layout.fillWidth: true
        visible: inspector.hasClip() && !inspector.isAudioClip()
    }

    // Audio first screen: volume, fades and mute are the three things a BGM
    // edit needs. Pan and keyframes stay under 高级.
    Label {
        visible: inspector.hasClip() && inspector.isAudioClip()
        text: "音量"
        color: "#cccccc"
    }
    Slider {
        id: volume
        objectName: "inspector-volume"
        visible: inspector.hasClip() && inspector.isAudioClip()
        Layout.fillWidth: true
        from: 0
        to: 200
        enabled: inspector.hasClip() && inspector.isAudioClip()
        property real pendingValue: 100
        onMoved: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipVolume(Timeline.selectedClipId,
                                       Math.round(value * 10))
            }
        }
        onPressedChanged: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                Timeline.setClipVolume(Timeline.selectedClipId,
                                       Math.round(pendingValue * 10))
            }
        }
        Binding {
            target: volume
            property: "value"
            value: inspector.clipField("volumeMilli", 1000) / 10
            when: !volume.pressed
        }
    }
    CheckBox {
        id: muteBox
        objectName: "inspector-mute"
        visible: inspector.hasClip() && inspector.isAudioClip()
        text: "静音"
        enabled: inspector.hasClip() && inspector.isAudioClip()
        property int lastVolume: 1000
        property string lastClipId: ""
        Component.onCompleted: {
            lastClipId = Timeline.selectedClipId
            const current = inspector.clipField("volumeMilli", 1000)
            lastVolume = current > 0 ? current : 1000
        }
        onToggled: {
            if (!inspector.hasClip())
                return
            if (checked) {
                lastVolume = Math.max(1, inspector.clipField("volumeMilli",
                                                             1000))
                Timeline.setClipVolume(Timeline.selectedClipId, 0)
            } else {
                Timeline.setClipVolume(Timeline.selectedClipId, lastVolume)
            }
        }
        // A plain checked binding would be broken by the first user toggle.
        // Re-apply it whenever the controller value or selection changes.
        Binding {
            target: muteBox
            property: "checked"
            value: inspector.clipField("volumeMilli", 1000) === 0
            when: !muteBox.pressed
        }
        Connections {
            target: Timeline
            function onSelectedClipChanged() {
                // Only reset when the identity changes: muting emits
                // selectedClipChanged too and must not overwrite lastVolume.
                const id = Timeline.selectedClipId
                if (id === muteBox.lastClipId)
                    return
                muteBox.lastClipId = id
                const current = inspector.clipField("volumeMilli", 1000)
                muteBox.lastVolume = current > 0 ? current : 1000
            }
        }
    }

    Label {
        visible: inspector.hasClip() && inspector.isAudioClip()
        text: "淡入（秒）"
        color: "#cccccc"
    }
    Slider {
        id: fadeIn
        objectName: "inspector-fadeIn"
        visible: inspector.hasClip() && inspector.isAudioClip()
        Layout.fillWidth: true
        from: 0
        to: 5
        enabled: inspector.hasClip() && inspector.isAudioClip()
        property real pendingValue: 0
        onMoved: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                inspector.commitFadeIn(value)
            }
        }
        onPressedChanged: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                inspector.commitFadeIn(pendingValue)
            }
        }
        Binding {
            target: fadeIn
            property: "value"
            value: inspector.clipField("fadeInUs", 0) / 1e6
            when: !fadeIn.pressed
        }
    }
    Label {
        visible: inspector.hasClip() && inspector.isAudioClip()
        text: "淡出（秒）"
        color: "#cccccc"
    }
    Slider {
        id: fadeOut
        objectName: "inspector-fadeOut"
        visible: inspector.hasClip() && inspector.isAudioClip()
        Layout.fillWidth: true
        from: 0
        to: 5
        enabled: inspector.hasClip() && inspector.isAudioClip()
        property real pendingValue: 0
        onMoved: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                inspector.commitFadeOut(value)
            }
        }
        onPressedChanged: {
            if (pressed) {
                pendingValue = value
            } else if (inspector.hasClip()) {
                inspector.commitFadeOut(pendingValue)
            }
        }
        Binding {
            target: fadeOut
            property: "value"
            value: inspector.clipField("fadeOutUs", 0) / 1e6
            when: !fadeOut.pressed
        }
    }

    Button {
        objectName: "inspector-advanced-toggle"
        Layout.fillWidth: true
        text: inspector.advancedOpen ? "收起高级 ▴" : "高级 ▾"
        onClicked: inspector.advancedOpen = !inspector.advancedOpen
    }

    // ------------------------------------------------------------------
    // 高级: keyframes, pan, preserve pitch and low-frequency detail.
    // ------------------------------------------------------------------
    ColumnLayout {
        objectName: "inspector-advanced-panel"
        Layout.fillWidth: true
        visible: inspector.advancedOpen
        spacing: 5

        CheckBox {
            id: preservePitch
            objectName: "inspector-preserve-pitch"
            text: "保持音高"
            enabled: inspector.hasClip()
            onClicked: if (inspector.hasClip())
                           Timeline.setClipSpeed(Timeline.selectedClipId,
                                                 inspector.currentSpeedMilli(),
                                                 checked)
            Binding {
                target: preservePitch
                property: "checked"
                value: inspector.clipField("preservePitch", false) === true
                when: !preservePitch.pressed
            }
        }

        Label {
            text: "声像"
            color: "#cccccc"
        }
        Slider {
            id: pan
            objectName: "inspector-pan"
            Layout.fillWidth: true
            from: -100
            to: 100
            enabled: inspector.hasClip() && inspector.isAudioClip()
            property real pendingValue: 0
            onMoved: {
                if (pressed) {
                    pendingValue = value
                } else if (inspector.hasClip()) {
                    Timeline.setClipPan(Timeline.selectedClipId,
                                        Math.round(value * 10))
                }
            }
            onPressedChanged: {
                if (pressed) {
                    pendingValue = value
                } else if (inspector.hasClip()) {
                    Timeline.setClipPan(Timeline.selectedClipId,
                                        Math.round(pendingValue * 10))
                }
            }
            Binding {
                target: pan
                property: "value"
                value: inspector.clipField("panMilli", 0) / 10
                when: !pan.pressed
            }
        }

        Label {
            text: "音量关键帧"
            color: "#cccccc"
        }
        ListView {
            id: keyframeList
            objectName: "inspector-keyframe-list"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(96, contentHeight)
            clip: true
            model: inspector.clipField("keyframes", [])

            delegate: RowLayout {
                required property int index
                required property var modelData

                width: ListView.view.width
                spacing: 4

                Label {
                    text: (modelData.timeUs / 1e6).toFixed(2) + "s"
                    color: "#999999"
                    font.pixelSize: 11
                }
                Label {
                    text: Math.round(modelData.volumeMilli / 10) + "%"
                    color: "#cccccc"
                    font.pixelSize: 11
                    Layout.fillWidth: true
                }
                ToolButton {
                    objectName: "inspector-keyframe-delete-" + index
                    text: "删"
                    padding: 2
                    font.pixelSize: 11
                    onClicked: inspector.removeKeyframe(index)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                objectName: "inspector-add-keyframe"
                text: "添加关键帧"
                enabled: inspector.hasClip() && inspector.isAudioClip()
                onClicked: inspector.addKeyframeAtPlayhead()
            }
            Label {
                text: "共 " + inspector.clipField("keyframeCount", 0)
                color: "#999999"
                font.pixelSize: 11
            }
        }
    }
}
