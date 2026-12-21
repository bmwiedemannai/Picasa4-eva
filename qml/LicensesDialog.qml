import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    modal: true
    anchors.centerIn: parent
    width: Math.min(720, parent ? parent.width - 48 : 720)
    height: Math.min(620, parent ? parent.height - 48 : 620)
    padding: 0
    standardButtons: Dialog.NoButton

    onOpened: {
        licensesFlickable.contentY = 0
    }

    background: Rectangle {
        color: "#f8fafc"
        border.color: "#cbd5e1"
        border.width: 1
        radius: 10
    }

    component LicenseCard: Rectangle {
        id: card
        property string heading: ""
        property string badge: ""
        property string description: ""
        property var links: []

        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + 28
        color: "#ffffff"
        border.color: "#e2e8f0"
        border.width: 1
        radius: 8

        ColumnLayout {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: card.heading
                    font.bold: true
                    font.pixelSize: Math.round(14 * appController.uiFontScale)
                    color: "#0f172a"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }

                Rectangle {
                    visible: card.badge.length > 0
                    radius: 4
                    color: "#eff6ff"
                    border.color: "#bfdbfe"
                    border.width: 1
                    implicitWidth: badgeLabel.implicitWidth + 14
                    implicitHeight: badgeLabel.implicitHeight + 6

                    Label {
                        id: badgeLabel
                        anchors.centerIn: parent
                        text: card.badge
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        font.bold: true
                        color: "#1e40af"
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                text: card.description
                wrapMode: Text.Wrap
                lineHeight: 1.32
                color: "#334155"
                font.pixelSize: Math.round(12.5 * appController.uiFontScale)
            }

            Flow {
                Layout.fillWidth: true
                spacing: 8
                visible: card.links.length > 0

                Repeater {
                    model: card.links
                    delegate: StyledButton {
                        text: modelData.label
                        onClicked: appController.openExternalUrl(modelData.url)
                    }
                }
            }
        }
    }

    contentItem: Rectangle {
        color: "#f8fafc"
        radius: 10
        clip: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 74
                color: "#ffffff"
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#e2e8f0"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("Licenses & Third-Party Notices")
                            font.bold: true
                            font.pixelSize: Math.round(17 * appController.uiFontScale)
                            color: "#0f172a"
                        }

                        Label {
                            text: qsTr("Open-source license details and notices for libraries bundled with Picasa 4 (ever).")
                            wrapMode: Text.Wrap
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#64748b"
                            Layout.fillWidth: true
                        }
                    }
                }
            }

            // Scrollable license cards
            Flickable {
                id: licensesFlickable
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: width
                contentHeight: contentCol.implicitHeight + 32
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                ColumnLayout {
                    id: contentCol
                    x: 16
                    y: 16
                    width: licensesFlickable.width - 32
                    spacing: 12

                    LicenseCard {
                        heading: qsTr("Picasa 4 (ever)")
                        badge: qsTr("GPL-3.0-or-later")
                        description: qsTr("Picasa 4 (ever) is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. Full license text is provided in the accompanying LICENSE file.")
                        links: [
                            { label: qsTr("GPL-3.0 License Text"), url: "https://www.gnu.org/licenses/gpl-3.0.html" },
                            { label: qsTr("Source Code (GitHub)"), url: "https://github.com/mrcodetastic/Picasa4-eva" }
                        ]
                    }

                    LicenseCard {
                        heading: qsTr("Qt 6")
                        badge: qsTr("LGPL-3.0")
                        description: qsTr("Uses Qt 6 (Core, Gui, Qml, Quick, QuickControls2, Sql, Concurrent, Multimedia, Network, image formats, and Qt5Compat). Copyright (C) The Qt Company Ltd. and other contributors. Qt libraries are dynamically linked and may be replaced with compatible versions under the LGPL terms.")
                        links: [
                            { label: qsTr("Qt 6.8.1 Source Archive"), url: "https://download.qt.io/archive/qt/6.8/6.8.1/" },
                            { label: qsTr("Qt Licensing"), url: "https://www.qt.io/licensing/" }
                        ]
                    }

                    LicenseCard {
                        heading: qsTr("FFmpeg (via Qt Multimedia)")
                        badge: qsTr("LGPL-2.1-or-later")
                        description: qsTr("Official release packages include Qt Multimedia's dynamically linked FFmpeg libraries built under LGPL terms. Copyright (C) the FFmpeg developers. These libraries may be replaced with compatible versions under the LGPL terms.")
                        links: [
                            { label: qsTr("FFmpeg Source & Downloads"), url: "https://ffmpeg.org/download.html" },
                            { label: qsTr("LGPL-2.1 License Text"), url: "https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html" }
                        ]
                    }

                    LicenseCard {
                        heading: qsTr("Microsoft Visual C++ Runtime")
                        badge: qsTr("Windows Only")
                        description: qsTr("Windows release packages redistribute the Microsoft Visual C++ Runtime libraries via windeployqt (--compiler-runtime) under the Microsoft Software License Terms. Copyright (C) Microsoft Corporation.")
                        links: [
                            { label: qsTr("Microsoft VC++ Redistributable Info"), url: "https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist" }
                        ]
                    }

                    LicenseCard {
                        heading: qsTr("OpenStreetMap Tiles")
                        badge: qsTr("ODbL")
                        description: qsTr("Map imagery shown in Map View and the Location inspector is fetched online at runtime and is not bundled with the application. Copyright (C) OpenStreetMap contributors.")
                        links: [
                            { label: qsTr("OpenStreetMap Copyright"), url: "https://www.openstreetmap.org/copyright" }
                        ]
                    }
                }
            }

            // Footer
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 54
                color: "#ffffff"
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 1
                    color: "#e2e8f0"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 12

                    Label {
                        text: qsTr("Full license texts are included in LICENSE, THIRD-PARTY-NOTICES.txt, and the licenses/ folder of release packages.")
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: "#64748b"
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    StyledButton {
                        variant: "primary"
                        text: qsTr("Close")
                        onClicked: root.close()
                    }
                }
            }
        }
    }
}
