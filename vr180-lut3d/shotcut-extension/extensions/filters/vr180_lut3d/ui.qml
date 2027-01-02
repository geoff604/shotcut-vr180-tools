// Settings panel of VR180 LUT (3D) for Shotcut (MIT License)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Shotcut.Controls as Shotcut
import org.shotcut.qml as Shotcut

Shotcut.KeyframableFilter {
    id: root

    readonly property real fullIntensity: 100

    function showFile() {
        const path = filter.get("file").trim().replace(/^"(.*)"$/, "$1");
        lutFile.url = path;
        const found = path !== "" && lutFile.exists();
        fileName.text = path === "" ? qsTr("No file chosen") : found ? lutFile.fileName : qsTr("File not found: %1").arg(path);
        fileName.color = found ? activePalette.text : "red";
        fileTip.text = path === "" ? qsTr("Click Open to choose a .cube file.") : path;
    }

    function showIntensity() {
        blockUpdate = true;
        intensity.value = filter.getDouble("intensity", getPosition());
        intensity.enabled = isSimpleKeyframesActive();
        intensityKeyframes.checked = filter.animateIn <= 0 && filter.animateOut <= 0 && filter.keyframeCount("intensity") > 0;
        blockUpdate = false;
    }

    function updateFades() {
        updateFilter("intensity", intensity.value, intensityKeyframes, null);
    }

    width: 350
    height: 130
    keyframableParameters: ["intensity"]
    startValues: [0]
    middleValues: [fullIntensity]
    endValues: [0]

    Component.onCompleted: {
        if (filter.isNew) {
            filter.set("intensity", fullIntensity);
            filter.savePreset(preset.parameters);
        }
        showFile();
        showIntensity();
    }

    SystemPalette {
        id: activePalette
    }

    Shotcut.File {
        id: lutFile
    }

    Shotcut.FileDialog {
        id: fileDialog

        title: qsTr("Open 3D LUT File")
        nameFilters: [qsTr("3D LUT Files (*.cube)"), qsTr("All Files (*)")]
        onAccepted: {
            lutFile.url = fileDialog.selectedFile;
            settings.openPath = lutFile.path;
            filter.set("file", lutFile.url);
            root.showFile();
        }
    }

    GridLayout {
        anchors.fill: parent
        anchors.margins: 8
        columns: 4

        Label {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Preset")
        }

        Shotcut.Preset {
            id: preset

            Layout.columnSpan: 3
            parameters: ["file", "intensity"]
            onBeforePresetLoaded: root.resetSimpleKeyframes()
            onPresetSelected: {
                root.initializeSimpleKeyframes();
                root.showFile();
                root.showIntensity();
            }
        }

        Shotcut.Button {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Open...")
            onClicked: fileDialog.open()
        }

        Label {
            id: fileName

            Layout.columnSpan: 3
            Layout.fillWidth: true
            elide: Text.ElideMiddle

            Shotcut.HoverTip {
                id: fileTip
            }
        }

        Label {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Intensity")
        }

        Shotcut.SliderSpinner {
            id: intensity

            minimumValue: 0
            maximumValue: 100
            decimals: 1
            suffix: " %"
            onValueChanged: root.updateFilter("intensity", value, intensityKeyframes, root.getPosition())
        }

        Shotcut.UndoButton {
            onClicked: intensity.value = root.fullIntensity
        }

        Shotcut.KeyframesButton {
            id: intensityKeyframes

            onToggled: {
                intensity.enabled = true;
                root.toggleKeyframes(checked, "intensity", intensity.value);
            }
        }

        Item {
            Layout.columnSpan: 4
            Layout.fillHeight: true
        }
    }

    Connections {
        function onChanged() {
            root.showFile();
            root.showIntensity();
        }

        function onInChanged() {
            root.updateFades();
        }

        function onOutChanged() {
            root.updateFades();
        }

        function onAnimateInChanged() {
            root.updateFades();
        }

        function onAnimateOutChanged() {
            root.updateFades();
        }

        target: filter
    }

    Connections {
        function onPositionChanged() {
            root.showIntensity();
        }

        target: producer
    }
}
