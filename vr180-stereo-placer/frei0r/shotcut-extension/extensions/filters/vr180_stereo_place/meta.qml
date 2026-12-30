import QtQuick
import org.shotcut.qml

Metadata {
    type: Metadata.Filter
    name: qsTr("VR180 Stereo Placer")
    keywords: "vr180 360 3d stereo text distance depth ipd"
    mlt_service: "frei0r.vr180_stereo_place"
    objectName: "vr180_stereo_place"
    qml: "ui.qml"
    allowMultiple: true

    keyframes {
        allowAnimateIn: false
        allowAnimateOut: false
        parameters: [
            Parameter { name: qsTr("Yaw");            property: "0"; isCurve: true; minimum: 0; maximum: 1 },
            Parameter { name: qsTr("Pitch");          property: "1"; isCurve: true; minimum: 0; maximum: 1 },
            Parameter { name: qsTr("Roll");           property: "2"; isCurve: true; minimum: 0; maximum: 1 },
            Parameter { name: qsTr("Horizontal FOV"); property: "3"; isCurve: true; minimum: 0; maximum: 1 },
            Parameter { name: qsTr("Distance");       property: "4"; isCurve: true; minimum: 0; maximum: 1 },
            Parameter { name: qsTr("IPD");            property: "5"; isCurve: true; minimum: 0; maximum: 1 }
        ]
    }
}
