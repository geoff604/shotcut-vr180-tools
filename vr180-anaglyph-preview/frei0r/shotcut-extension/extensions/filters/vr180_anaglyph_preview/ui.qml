import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.shotcut.qml
import Shotcut.Controls as Shotcut

Item {
    width: 360
    height: 310

    property bool blockUpdate: true

    function clamp01(v) {
        return Math.max(0.0, Math.min(1.0, v))
    }

    function setControls() {
        blockUpdate = true
        enableCheck.checked = filter.getDouble('0') >= 0.5
        modeCombo.currentIndex = Math.max(0, Math.min(5, Math.round(filter.getDouble('1') * 5.0)))
        inputCombo.currentIndex = Math.max(0, Math.min(2, Math.round(filter.getDouble('2') * 2.0)))
        framingCombo.currentIndex = Math.max(0, Math.min(2, Math.round(filter.getDouble('3') * 2.0)))
        swapCheck.checked = filter.getDouble('4') >= 0.5
        linearCheck.checked = filter.getDouble('5') >= 0.5
        brightnessSlider.value = 0.5 + filter.getDouble('6') * 1.5
        convergenceSlider.value = Math.round((filter.getDouble('7') - 0.5) * 400.0)
        blockUpdate = false
    }

    function applyDefaults() {
        filter.set('0', 1.0)
        filter.set('1', 0.0)
        filter.set('2', 0.0)
        filter.set('3', 0.0)
        filter.set('4', 0.0)
        filter.set('5', 0.0)
        filter.set('6', (1.0 - 0.5) / 1.5)
        filter.set('7', 0.5)
        setControls()
    }

    Component.onCompleted: {
        if (filter.isNew) {
            applyDefaults()
        } else {
            setControls()
        }
    }

    GridLayout {
        columns: 2
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 8
        rowSpacing: 8
        columnSpacing: 8

        CheckBox {
            id: enableCheck
            Layout.columnSpan: 2
            font.bold: true
            text: qsTr("Enable Anaglyph Preview")
            onToggled: {
                if (!blockUpdate) filter.set('0', checked ? 1.0 : 0.0)
            }
        }

        Label {
            Layout.columnSpan: 2
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.85
            text: qsTr("OUTPUT / ADJUSTMENT CLIP ONLY — Uncheck or hide track before exporting.")
        }

        Label { text: qsTr("Glasses Mode"); Layout.alignment: Qt.AlignRight }
        ComboBox {
            id: modeCombo
            Layout.fillWidth: true
            model: [
                qsTr("Dubois Red/Cyan (Best 3D)"),
                qsTr("Color Red/Cyan (Fastest)"),
                qsTr("Half-Color Red/Cyan"),
                qsTr("Mono Red/Cyan (Grayscale)"),
                qsTr("Pure Red/Blue (Classic Mono)"),
                qsTr("Pure Red/Blue (Color)")
            ]
            onCurrentIndexChanged: {
                if (!blockUpdate) filter.set('1', currentIndex / 5.0)
            }
        }

        Label { text: qsTr("Input Layout"); Layout.alignment: Qt.AlignRight }
        ComboBox {
            id: inputCombo
            Layout.fillWidth: true
            model: [
                qsTr("Side-by-Side (Full / VR180)"),
                qsTr("Side-by-Side (Half / Squeezed)"),
                qsTr("Top-Bottom (Over-Under)")
            ]
            onCurrentIndexChanged: {
                if (!blockUpdate) filter.set('2', currentIndex / 2.0)
            }
        }

        Label { text: qsTr("Preview Framing"); Layout.alignment: Qt.AlignRight }
        ComboBox {
            id: framingCombo
            Layout.fillWidth: true
            model: [
                qsTr("Centered (True Aspect)"),
                qsTr("Zoom Crop (Fill Frame)"),
                qsTr("Full Frame (Stretch)")
            ]
            onCurrentIndexChanged: {
                if (!blockUpdate) filter.set('3', currentIndex / 2.0)
            }
        }

        Item { width: 1; height: 1 }
        CheckBox {
            id: swapCheck
            text: qsTr("Swap Eyes (Red on Right)")
            onToggled: {
                if (!blockUpdate) filter.set('4', checked ? 1.0 : 0.0)
            }
        }

        Item { width: 1; height: 1 }
        CheckBox {
            id: linearCheck
            enabled: modeCombo.currentIndex === 0
            text: qsTr("Linear-Light Dubois")
            onToggled: {
                if (!blockUpdate) filter.set('5', checked ? 1.0 : 0.0)
            }
        }

        Label { text: qsTr("Brightness Boost"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: brightnessSlider
            minimumValue: 0.5
            maximumValue: 2.0
            stepSize: 0.05
            decimals: 2
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('6', clamp01((value - 0.5) / 1.5))
            }
        }

        Label { text: qsTr("Convergence"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: convergenceSlider
            minimumValue: -200
            maximumValue: 200
            stepSize: 1
            decimals: 0
            suffix: " px"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('7', clamp01((value + 200.0) / 400.0))
            }
        }

        Button {
            text: qsTr("Reset All")
            Layout.columnSpan: 2
            onClicked: applyDefaults()
        }
    }
}
