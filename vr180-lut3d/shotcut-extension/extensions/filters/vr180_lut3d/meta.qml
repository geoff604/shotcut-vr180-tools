import QtQuick
import org.shotcut.qml

Metadata {
    type: Metadata.Filter
    objectName: "vr180Lut3d"
    name: qsTr("VR180 LUT (3D)")
    keywords: "vr180 lookup table color colour grade cube lut (3d) intensity #rgba #10bit #color"
    mlt_service: "openfx.com.geoffmobile.vr180_lut3d"
    qml: "ui.qml"

    keyframes {
        allowAnimateIn: true
        allowAnimateOut: true
        simpleProperties: ["intensity"]
        parameters: [
            Parameter {
                name: qsTr("Intensity")
                property: "intensity"
                isCurve: true
                minimum: 0
                maximum: 100
            }
        ]
    }
}
