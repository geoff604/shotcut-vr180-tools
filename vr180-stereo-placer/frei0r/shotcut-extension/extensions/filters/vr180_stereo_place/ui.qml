import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.shotcut.qml
import Shotcut.Controls as Shotcut

Item {
    width: 350
    height: 310

    property bool blockUpdate: true

    function clamp01(v) {
        return Math.max(0.0, Math.min(1.0, v))
    }

    function setControls() {
        blockUpdate = true
        yawSlider.value   = filter.getDouble('0') * 180.0 - 90.0
        pitchSlider.value = filter.getDouble('1') * 180.0 - 90.0
        rollSlider.value  = filter.getDouble('2') * 360.0 - 180.0
        hfovSlider.value  = 10.0 + filter.getDouble('3') * 140.0
        distSlider.value  = 0.1 + filter.getDouble('4') * 19.9
        ipdSlider.value   = 50.0 + filter.getDouble('5') * 25.0
        infCheck.checked  = filter.getDouble('6') >= 0.5
        blockUpdate = false
    }

    function applyDefaults() {
        filter.set('0', 0.5)
        filter.set('1', 0.5)
        filter.set('2', 0.5)
        filter.set('3', (90.0 - 10.0) / 140.0)
        filter.set('4', (3.0 - 0.1) / 19.9)
        filter.set('5', (63.0 - 50.0) / 25.0)
        filter.set('6', 0.0)
        setControls()
    }

    function convergenceDeg() {
        if (infCheck.checked) return 0.0
        return Math.atan((ipdSlider.value / 1000.0) / (2.0 * distSlider.value)) * 180.0 / Math.PI
    }

    function comfortText() {
        if (infCheck.checked) return qsTr("Optical infinity (zero disparity)")
        if (distSlider.value < 1.2) return qsTr("Close — high eye-strain risk")
        if (distSlider.value <= 4.0) return qsTr("Optimal VR reading zone (2–4 m)")
        return qsTr("Distant — subtle stereo depth")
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

        Label { text: qsTr("Yaw"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: yawSlider
            minimumValue: -90.0
            maximumValue: 90.0
            stepSize: 0.5
            decimals: 1
            suffix: " °"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('0', clamp01((value + 90.0) / 180.0))
            }
        }

        Label { text: qsTr("Pitch"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: pitchSlider
            minimumValue: -90.0
            maximumValue: 90.0
            stepSize: 0.5
            decimals: 1
            suffix: " °"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('1', clamp01((value + 90.0) / 180.0))
            }
        }

        Label { text: qsTr("Roll"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: rollSlider
            minimumValue: -180.0
            maximumValue: 180.0
            stepSize: 0.5
            decimals: 1
            suffix: " °"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('2', clamp01((value + 180.0) / 360.0))
            }
        }

        Label { text: qsTr("Horizontal FOV"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: hfovSlider
            minimumValue: 10.0
            maximumValue: 150.0
            stepSize: 1.0
            decimals: 1
            suffix: " °"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('3', clamp01((value - 10.0) / 140.0))
            }
        }

        Label { text: qsTr("Distance"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: distSlider
            enabled: !infCheck.checked
            minimumValue: 0.1
            maximumValue: 20.0
            stepSize: 0.05
            decimals: 2
            suffix: " m"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('4', clamp01((value - 0.1) / 19.9))
            }
        }

        Label { text: qsTr("IPD"); Layout.alignment: Qt.AlignRight }
        Shotcut.SliderSpinner {
            id: ipdSlider
            enabled: !infCheck.checked
            minimumValue: 50.0
            maximumValue: 75.0
            stepSize: 0.5
            decimals: 1
            suffix: " mm"
            Layout.fillWidth: true
            onValueChanged: {
                if (!blockUpdate) filter.set('5', clamp01((value - 50.0) / 25.0))
            }
        }

        Item { width: 1; height: 1 }
        CheckBox {
            id: infCheck
            text: qsTr("Lock at optical infinity (∞)")
            onToggled: {
                if (!blockUpdate) filter.set('6', checked ? 1.0 : 0.0)
            }
        }

        Label {
            Layout.columnSpan: 2
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.85
            text: qsTr("Eye angle: ±%1°   •   %2")
                .arg(convergenceDeg().toFixed(2))
                .arg(comfortText())
        }

        Button {
            text: qsTr("Reset All")
            Layout.columnSpan: 2
            onClicked: applyDefaults()
        }
    }
}
