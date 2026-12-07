import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Pinboard 1.0

ApplicationWindow {
    id: window
    required property var board
    width: 1000
    height: 680
    visible: true
    title: qsTr("Media Pinboard")
    color: "transparent"

    FileDialog {
        id: picker
        fileMode: FileDialog.OpenFiles
        onAccepted: board.importFiles(selectedFiles, view.center)
    }

    Shortcut { sequences: [StandardKey.Open]; onActivated: picker.open() }
    Shortcut {
        sequences: [StandardKey.Paste]
        onActivated: board.paste(view.center)
    }
    Shortcut {
        sequences: ["Ctrl+=", "Ctrl++"]
        onActivated: board.zoom(view.center, 1.15)
    }
    Shortcut {
        sequence: "Ctrl+-"
        onActivated: board.zoom(view.center, 1 / 1.15)
    }
    Shortcut { sequence: "Ctrl+0"; onActivated: board.zoomTo(view.center, 1) }
    Shortcut { sequence: "Delete"; onActivated: board.removeSelected() }
    Shortcut { sequence: "Backspace"; onActivated: board.removeSelected() }

    Shortcut { sequences: ["Return", "Enter", "E"]; onActivated: board.editSelectedText() }

    Item {
        id: view
        readonly property point center: Qt.point(width / 2, height / 2)
        anchors.fill: parent
        clip: true

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: board.select(-1)
        }
        DropArea {
            anchors.fill: parent
            onDropped: drop => {
                if (drop.hasUrls)
                    board.importFiles(drop.urls, Qt.point(drop.x, drop.y))
            }
        }

        Item {
            id: world
            x: board.offset.x + pan.delta.x
            y: board.offset.y + pan.delta.y
            scale: board.scale
            transformOrigin: Item.TopLeft

            Repeater {
                model: board
                delegate: Rectangle {
                    id: card
                    required property int index
                    required property url sourceUrl
                    required property string fileName
                    required property int mediaKind
                    required property bool present
                    required property real cardX
                    required property real cardY
                    required property real cardWidth
                    required property real cardHeight
                    required property int depth
                    required property string cardText
                    readonly property bool isText: mediaKind === 4

                    property point moveDelta: Qt.point(0, 0)
                    property real resizeFactor: 1
                    property point resizeAnchor: Qt.point(0, 0)
                    property size textSize: Qt.size(cardWidth, cardHeight)
                    x: cardX + moveDelta.x + resizeAnchor.x * (cardWidth - width)
                    y: cardY + moveDelta.y + resizeAnchor.y * (cardHeight - height)
                    z: depth
                    width: isText ? textSize.width : cardWidth * resizeFactor
                    height: isText ? textSize.height : cardHeight * resizeFactor
                    color: "#151920"
                    border.color: board.selected === index ? "#76c8ff" : "#586272"
                    border.width: 2
                    clip: true

                    Loader {
                        id: media
                        anchors.fill: parent
                        anchors.margins: 2
                        sourceComponent: !card.present || card.mediaKind === 0 ? fileTile
                            : card.mediaKind === 1 ? stillImage
                            : card.mediaKind === 2 ? animation : card.isText ? textTile : video
                    }

                    MouseArea {
                        anchors.fill: parent
                        property point origin
                        onPressed: mouse => {
                            origin = mapToItem(world, mouse.x, mouse.y)
                            board.select(card.index)
                        }
                        onPositionChanged: mouse => {
                            if (pressed) {
                                const p = mapToItem(world, mouse.x, mouse.y)
                                card.moveDelta = Qt.point(p.x - origin.x, p.y - origin.y)
                            }
                        }
                        onReleased: {
                            if (card.moveDelta.x || card.moveDelta.y)
                                board.move(card.index, Qt.point(card.x, card.y))
                            card.moveDelta = Qt.point(0, 0)
                        }
                        onCanceled: card.moveDelta = Qt.point(0, 0)
                        onDoubleClicked: board.open(card.index)
                    }

                    Row {
                        visible: card.present && card.mediaKind === 3 && media.item !== null
                        anchors.bottom: parent.bottom
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: 4
                        Button {
                            objectName: "playbackButton"
                            text: media.item && media.item.playing ? qsTr("Pause") : qsTr("Play")
                            onClicked: {
                                board.select(card.index)
                                media.item.togglePlayback()
                            }
                        }
                        Button {
                            objectName: "muteButton"
                            text: media.item && media.item.muted ? qsTr("Unmute") : qsTr("Mute")
                            onClicked: {
                                board.select(card.index)
                                media.item.muted = !media.item.muted
                            }
                        }
                    }

                    Repeater {
                        model: [Qt.TopLeftCorner, Qt.TopRightCorner,
                                Qt.BottomLeftCorner, Qt.BottomRightCorner]
                        delegate: Rectangle {
                            id: grip
                            required property int modelData
                            readonly property bool isLeft: modelData === Qt.TopLeftCorner
                                || modelData === Qt.BottomLeftCorner
                            readonly property bool isTop: modelData === Qt.TopLeftCorner
                                || modelData === Qt.TopRightCorner
                            visible: board.selected === card.index
                            width: Math.min(card.width / 3, card.height / 3, 12 / board.scale)
                            height: width
                            x: isLeft ? 0 : card.width - width
                            y: isTop ? 0 : card.height - height
                            color: "#76c8ff"

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: grip.isLeft === grip.isTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                                property point origin
                                onPressed: mouse => {
                                    origin = mapToItem(world, mouse.x, mouse.y)
                                    card.textSize = Qt.size(card.cardWidth, card.cardHeight)
                                    card.resizeAnchor = Qt.point(grip.isLeft ? 1 : 0, grip.isTop ? 1 : 0)
                                }
                                onPositionChanged: mouse => {
                                    if (!pressed)
                                        return
                                    const p = mapToItem(world, mouse.x, mouse.y)
                                    const w = card.cardWidth * (grip.isLeft ? -1 : 1)
                                    const h = card.cardHeight * (grip.isTop ? -1 : 1)
                                    if (card.isText) {
                                        card.textSize = Qt.size(
                                            Math.max(16, Math.min(10000, card.cardWidth + (grip.isLeft ? -1 : 1) * (p.x - origin.x))),
                                            Math.max(16, Math.min(10000, card.cardHeight + (grip.isTop ? -1 : 1) * (p.y - origin.y))))
                                        return
                                    }
                                    const delta = (w * (p.x - origin.x) + h * (p.y - origin.y))
                                        / (w * w + h * h)
                                    const edge = Math.max(card.cardWidth, card.cardHeight)
                                    card.resizeFactor = Math.max(32 / edge, Math.min(10000 / edge, 1 + delta))
                                }
                                onReleased: {
                                    if (card.width !== card.cardWidth || card.height !== card.cardHeight)
                                        board.resize(card.index, Qt.size(card.width, card.height),
                                                     Qt.point(card.x, card.y))
                                    card.resizeFactor = 1
                                    card.textSize = Qt.binding(() => Qt.size(card.cardWidth, card.cardHeight))
                                }
                                onCanceled: {
                                    card.resizeFactor = 1
                                    card.textSize = Qt.binding(() => Qt.size(card.cardWidth, card.cardHeight))
                                }
                            }
                        }
                    }

                    Component {
                        id: textTile
                        Text {
                            text: card.cardText
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: "#e8eef8"
                            padding: 8
                            font.pixelSize: 15
                        }
                    }
                    Component {
                        id: fileTile
                        Column {
                            anchors.centerIn: parent
                            width: parent.width - 16
                            spacing: 4
                            Label {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: card.present ? "▤" : qsTr("Missing file")
                                font.pixelSize: 18
                                color: "#e0e8f4"
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: card.fileName
                                elide: Text.ElideMiddle
                                color: "#e0e8f4"
                            }
                        }
                    }
                    Component {
                        id: stillImage
                        Image {
                            source: card.sourceUrl
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            Label {
                                anchors.centerIn: parent
                                visible: parent.status === Image.Error
                                text: qsTr("Cannot display image")
                                color: "white"
                            }
                        }
                    }
                    Component {
                        id: animation
                        BoardAnimation {
                            source: card.sourceUrl
                            Label {
                                anchors.centerIn: parent
                                visible: parent.failed
                                text: qsTr("Cannot display animation")
                                color: "white"
                            }
                        }
                    }
                    Component {
                        id: video
                        BoardVideo {
                            source: card.sourceUrl
                            Label {
                                anchors.centerIn: parent
                                width: parent.width
                                wrapMode: Text.Wrap
                                horizontalAlignment: Text.AlignHCenter
                                text: parent.error
                                color: "white"
                            }
                        }
                    }
                }
            }
        }

        MouseArea {
            id: pan
            anchors.fill: parent
            acceptedButtons: Qt.MiddleButton
            property point origin
            property point delta: Qt.point(0, 0)
            onPressed: mouse => { origin = Qt.point(mouse.x, mouse.y) }
            onPositionChanged: mouse => {
                if (pressed)
                    delta = Qt.point(mouse.x - origin.x, mouse.y - origin.y)
            }
            onReleased: mouse => {
                board.pan(Qt.point(board.offset.x + mouse.x - origin.x,
                                   board.offset.y + mouse.y - origin.y))
                delta = Qt.point(0, 0)
            }
            onCanceled: delta = Qt.point(0, 0)
        }
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => board.zoom(Qt.point(event.x, event.y),
                                         Math.pow(1.15, event.angleDelta.y / 120))
        }
        PinchHandler {
            target: null
            onScaleChanged: delta => board.zoom(centroid.position, delta)
        }

        component FloatingButton: RoundButton {
            id: floating
            z: 1000
            contentItem: Text {
                text: floating.text
                font: floating.font
                color: "#e8eef8"
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: height / 2
                color: floating.down ? "#3a4558" : (floating.hovered ? "#2f3848" : "#262d3a")
                border.color: floating.hovered ? "#76c8ff" : "#586272"
                border.width: 1
            }
        }

        FloatingButton {
            id: addButton
            objectName: "addButton"
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 16
            width: 40
            height: 40
            text: "+"
            font.pixelSize: 22
            onClicked: picker.open()
        }
        FloatingButton {
            objectName: "zoomButton"
            anchors.right: addButton.left
            anchors.rightMargin: 8
            anchors.verticalCenter: addButton.verticalCenter
            visible: Math.abs(board.scale - 1) > 0.01
            height: 28
            leftPadding: 10
            rightPadding: 10
            text: Math.round(board.scale * 100) + "%"
            font.pixelSize: 13
            onClicked: board.zoomTo(view.center, 1)
        }

        Label {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            visible: text.length > 0
            padding: 8
            color: "#fff2cf"
            wrapMode: Text.Wrap
            background: Rectangle { color: "#513b22" }
            text: board.status
        }
    }
}
