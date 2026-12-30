import QtQuick
import org.shotcut.qml

Metadata {
    type: Metadata.Filter
    name: qsTr("VR180 Anaglyph Preview")
    keywords: "vr180 3d stereo anaglyph red cyan blue glasses preview"
    mlt_service: "frei0r.vr180_anaglyph_preview"
    objectName: "vr180_anaglyph_preview"
    qml: "ui.qml"
    allowMultiple: false
}
