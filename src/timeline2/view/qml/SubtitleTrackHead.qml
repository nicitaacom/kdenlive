/*
    SPDX-FileCopyrightText: 2017-2021 Jean-Baptiste Mardelle <jb@kdenlive.org>
    SPDX-FileCopyrightText: 2021 Julius Künzel <julius.kuenzel@kde.org>

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

pragma ComponentBehavior: Bound

import QtQuick 2.15
import QtQuick.Controls 2.15

import org.kde.ki18n

import org.kde.kdenlive as K


Rectangle {
    id: trackHeader

    required property K.TimelineController timeline
    required property K.TimelineItemModel controller
    required property int collapsedHeight
    required property bool collapsed
    required property bool isDisabled
    required property bool isLocked
    required property color trackHeaderColor
    required property color selectedTrackColor
    required property color frameColor
    required property int trackTagWidth
    required property bool isSubtitleTrackVisible
    readonly property bool current: !!controller && controller.isSubtitleTrack(timeline.activeTrack)

    signal toogleExpandTrack()

    SystemPalette { id: activePalette }

    function animateLock() {
        flashLock.restart();
    }

    visible: height > 0
    color: current ? Qt.tint(trackHeaderColor, selectedTrackColor) : trackHeaderColor
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: trackHeader.frameColor
    }
    Rectangle {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: trackHeader.current ? 2 : 1
        color: trackHeader.current ? activePalette.highlight : trackHeader.frameColor
    }
    MouseArea {
        anchors.fill: parent
        onClicked: {
            trackHeader.timeline.activeTrack = -2
        }
    }
    ToolButton {
        id: expandSubButton
        focusPolicy: Qt.NoFocus
        anchors.left: parent.left
        anchors.leftMargin: 1.5 * K.UiUtils.baseSizeMedium
        width: trackHeader.collapsedHeight
        height: trackHeader.collapsedHeight
        icon.name: trackHeader.collapsed ? "go-next" : "go-down"
        onClicked: {
            trackHeader.toogleExpandTrack()
        }
    }
    ComboBox {
        id: subLabel
        model: trackHeader.timeline.subtitlesList
        property int subIndex: trackHeader.timeline.activeSubPosition
        onSubIndexChanged: {
            subLabel.currentIndex = subIndex
        }
        anchors.right: parent.right
        anchors.top: expandSubButton.bottom
        anchors.left: subtitleLayerIndicator.right
        visible: (trackHeader.isSubtitleTrackVisible && !trackHeader.collapsed)
        flat: true
        onActivated: index => {
            trackHeader.timeline.subtitlesMenuActivatedAsync(index)
        }
    }

    Row {
        id: subButtonsRow
        width: childrenRect.width
        x: Math.max(2 * trackHeader.collapsedHeight + 2, parent.width - width - 4)
        spacing: 0
        ToolButton {
            id: warningButton
            visible: trackHeader.timeline.subtitlesWarning
            focusPolicy: Qt.NoFocus
            icon.name: "data-warning"
            width: trackHeader.collapsedHeight
            height: trackHeader.collapsedHeight
            onClicked: trackHeader.timeline.subtitlesWarningDetails()
            ToolTip {
                visible: warningButton.hovered
                font: K.UiUtils.smallestReadableFont
                delay: 1500
                timeout: 5000
                background: Rectangle {
                    color: activePalette.alternateBase
                    border.color: activePalette.light
                }
                contentItem: Label {
                    color: activePalette.text
                    text: KI18n.i18n("Click to see details")
                }
            }
        }
        ToolButton {
            id: analyseButton
            focusPolicy: Qt.NoFocus
            icon.name: "text-speak"
            width: trackHeader.collapsedHeight
            height: trackHeader.collapsedHeight
            onClicked: K.Core.triggerAction('audio_recognition')
            ToolTip.visible: hovered
            ToolTip.delay: 1500
            ToolTip.timeout: 5000
            ToolTip.text: KI18n.i18n("Speech recognition")
        }
        ToolButton {
            id: muteButton
            focusPolicy: Qt.NoFocus
            icon.name: trackHeader.isDisabled ? "view-hidden" : "view-visible"
            width: trackHeader.collapsedHeight
            height: trackHeader.collapsedHeight
            onClicked: K.Core.triggerAction('disable_subtitle')
            ToolTip.visible: hovered
            ToolTip.delay: 1500
            ToolTip.timeout: 5000
            ToolTip.text: trackHeader.isDisabled ? KI18n.i18n("Show") : KI18n.i18n("Hide")
        }

        ToolButton {
            id: lockButton
            width: trackHeader.collapsedHeight
            height: trackHeader.collapsedHeight
            focusPolicy: Qt.NoFocus
            icon.name: trackHeader.isLocked ? "lock" : "unlock"
            onClicked: K.Core.triggerAction('lock_subtitle')
            ToolTip.visible: hovered
            ToolTip.delay: 1500
            ToolTip.timeout: 5000
            ToolTip.text: trackHeader.isLocked ? KI18n.i18n("Unlock track") : KI18n.i18n("Lock track")
            SequentialAnimation {
                id: flashLock
                loops: 3
                ParallelAnimation {
                    ScaleAnimator {target: lockButton; from: 1; to: 1.2; duration: 120}
                }
                ParallelAnimation {
                    ScaleAnimator {target: lockButton; from: 1.6; to: 1; duration: 120}
                }
            }
        }
    }
    Column {
        id: subtitleLayerIndicator
        width: trackHeader.trackTagWidth
        height: trackHeader.height
        anchors.left: expandSubButton.right
        anchors.top: trackHeader.top
        anchors.bottom: trackHeader.bottom
        visible: trackHeader.timeline.maxSubLayer > 0 && trackHeader.isSubtitleTrackVisible && !trackHeader.collapsed

        Repeater {
            model: subtitleLayerIndicator.visible ? trackHeader.timeline.maxSubLayer + 1 : 0
            id: subLayerRepeater
            delegate: Rectangle {
                id: layerLabel
                required property int index
                height: trackHeader.height / subLayerRepeater.count
                width: subtitleLayerIndicator.width
                color: activePalette.base
                border.color: trackHeader.frameColor
                Text {
                    id: name
                    font: K.UiUtils.smallestReadableFont
                    text: "S" + layerLabel.index
                    color: activePalette.text
                    anchors.centerIn: layerLabel
                }
            }
        }
    }
}
