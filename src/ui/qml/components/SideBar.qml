import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Window
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

Rectangle {
    id: root
    width: Theme.sidebarWidth
    color: Theme.rail

    Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.border; z: 1 }

    signal addRequested()
    signal deviceClicked(int row)      // open this camera in Live View
    signal openSettings(int row)       // open Device Settings for this row
    signal cameraProperties(int row)   // show the camera properties dialog
    signal nvrProperties(var host)     // show the NVR properties dialog (hostInfo map)

    // Collapsed NVR hosts (hostId key -> true). Reassigned wholesale so the
    // bindings that read it re-evaluate (QML doesn't observe deep mutation).
    property var collapsed: ({})
    function toggleCollapse(key) {
        var c = Object.assign({}, collapsed);
        c[key] = !c[key];
        collapsed = c;
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 12
            Layout.topMargin: 16
            Layout.bottomMargin: 10
            Text {
                text: qsTr("DEVICES")
                color: Theme.textMuted
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.letterSpacing: 0.9
            }
            Item { Layout.fillWidth: true }
            Rectangle {
                width: 28
                height: 28
                radius: 8
                color: addArea.containsMouse ? Theme.accentDim : Theme.surfaceAlt
                border.color: addArea.containsMouse ? Theme.accent : Theme.border
                Text {
                    anchors.centerIn: parent
                    text: "+"
                    color: Theme.text
                    font.pixelSize: 17
                }
                MouseArea {
                    id: addArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.addRequested()
                }
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            model: Devices.ordered
            clip: true
            spacing: 2

            // Group channels under their host. The header renders only for NVRs
            // (a standalone camera is its own host — no redundant parent row).
            section.property: "hostId"
            section.criteria: ViewSection.FullString
            section.delegate: Rectangle {
                id: nvrHeader
                required property string section
                // hostInfo() is a plain call, not a notifyable property, so a
                // bare `host: Devices.hostInfo(...)` binding would go stale on
                // model changes. Drive it off BOTH `section` (so a reused section
                // delegate re-reads for its new host — the stuck-"connecting"
                // header after a remove+re-add) AND `_rev`, bumped on every model
                // change (so counts/status track a live host). An EMPTY map is
                // returned for a section whose rows are momentarily absent
                // mid-swap; it is truthy, so every `host ? host.x : …` guard
                // slipped through and read undefined fields ("undefined ·
                // undefined/undefined cameras"). Normalise empty to null so the
                // guards hide the header cleanly instead.
                property int _rev: 0
                readonly property var host: {
                    _rev; // re-evaluate on any model change
                    var h = Devices.hostInfo(parseInt(section));
                    return (h && h.channelCount !== undefined) ? h : null;
                }
                property bool isNvr: host && host.kind === "nvr"
                readonly property bool inTrouble:
                    host && (host.problem === "unreachable" || host.problem === "auth"
                             || host.problem === "locked")
                Connections {
                    target: Devices
                    function onDataChanged() { nvrHeader._rev++; }
                    function onCountChanged() { nvrHeader._rev++; }
                    function onRowsInserted() { nvrHeader._rev++; }
                    function onRowsRemoved() { nvrHeader._rev++; }
                    function onModelReset() { nvrHeader._rev++; }
                }
                width: ListView.view.width
                // Grow with the host row rather than assuming a fixed height;
                // the list has to reserve that height before the first channel
                // is laid out or the header paints over it at large font sizes.
                height: isNvr ? Math.max(62, headerColumn.implicitHeight + 24) + 10 : 0
                // ListView drives section-item visibility itself and forces it
                // back on, so `visible: isNvr` alone doesn't hide a standalone
                // camera's header — it stayed shown at height 0 and its content
                // overflowed onto the camera row below. Clip, and gate the
                // content and input on isNvr directly.
                visible: isNvr
                clip: true
                color: "transparent"
                onIsNvrChanged: if (ListView.view) ListView.view.forceLayout()

                // The NVR as a card, like the Settings page's NVR card.
                Rectangle {
                    visible: nvrHeader.isNvr
                    anchors.fill: parent
                    anchors.bottomMargin: 6
                    anchors.topMargin: 4
                    radius: 10
                    color: nvrHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: nvrHeader.inTrouble ? Theme.dangerBorder : Theme.border
                }
                RowLayout {
                    visible: nvrHeader.isNvr
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    anchors.topMargin: 4
                    anchors.bottomMargin: 6
                    spacing: 10
                    Rectangle {
                        implicitWidth: 38; implicitHeight: 38; radius: 8
                        color: Theme.nvrTile
                        Layout.alignment: Qt.AlignVCenter
                        IconImage {
                            anchors.centerIn: parent
                            source: "qrc:/icons/ui/nav-storage.png"
                            sourceSize: Qt.size(20, 20)
                            color: nvrHeader.host && nvrHeader.host.online ? Theme.scopeNvr : Theme.textMuted
                        }
                    }
                    ColumnLayout {
                        id: headerColumn
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Text {
                                Layout.maximumWidth: Math.ceil(implicitWidth) // layouts round down; a fraction short elides
                                Layout.fillWidth: true
                                text: nvrHeader.host ? nvrHeader.host.name : ""
                                color: Theme.text; font.pixelSize: 14; font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                text: nvrHeader.host ? nvrHeader.host.addr : ""
                                color: Theme.textMuted; font.pixelSize: 11
                                Layout.alignment: Qt.AlignBaseline
                            }
                            Item { Layout.fillWidth: true }
                        }
                        Row {
                            spacing: 5
                            Rectangle {
                                width: 7; height: 7; radius: 3.5
                                anchors.verticalCenter: parent.verticalCenter
                                color: nvrHeader.host && nvrHeader.host.online ? Theme.online
                                     : nvrHeader.inTrouble ? Theme.danger : Theme.textMuted
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: nvrHeader.width - 92
                                text: {
                                    var h = nvrHeader.host;
                                    // Never string-concat a not-yet-populated host
                                    // into "undefined · undefined/undefined": show
                                    // its status (or connecting) until counts exist.
                                    if (!h || h.channelCount === undefined)
                                        return h && h.status ? h.status : qsTr("connecting…");
                                    // Lead with the problem when there is one —
                                    // "0/1 cameras" alone explains nothing.
                                    if (nvrHeader.inTrouble)
                                        return h.status;
                                    return h.model + " · " + h.onlineCount
                                           + "/" + h.channelCount + qsTr(" online");
                                }
                                color: nvrHeader.inTrouble ? Theme.dangerText : Theme.textMuted
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                    }
                    Text {
                        text: "▾"
                        rotation: root.collapsed[nvrHeader.section] ? -90 : 0
                        Behavior on rotation { NumberAnimation { duration: 120 } }
                        color: Theme.textMuted; font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }
                }
                HoverHandler { id: nvrHover; enabled: nvrHeader.isNvr }
                MouseArea {
                    id: headerArea
                    enabled: nvrHeader.isNvr
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // Left-click expands/collapses the camera list; only
                    // right-click brings up the management menu.
                    onClicked: (m) => {
                        if (dragging)
                            return;
                        if (m.button === Qt.RightButton)
                            nvrMenu.popup();
                        else
                            root.toggleCollapse(nvrHeader.section);
                    }
                    // Dragging it moves the NVR, with its cameras, in the list.
                    preventStealing: dragging || !touch
                    property real pressX: 0
                    property real pressY: 0
                    property bool touch: false
                    property bool dragging: false
                    onPressed: (m) => {
                        pressX = m.x; pressY = m.y; dragging = false;
                        touch = m.source !== Qt.MouseEventNotSynthesized;
                    }
                    onPositionChanged: (m) => {
                        if (!(m.buttons & Qt.LeftButton))
                            return;
                        if (!dragging && nvrHeader.host
                            && root.isDrag(m.x - pressX, m.y - pressY, touch)) {
                            dragging = true;
                            dragCard.pickUp(nvrHeader.host.name, parseInt(nvrHeader.section), -1);
                        }
                        if (dragging)
                            dragCard.moveTo(headerArea, m.x, m.y);
                    }
                    onReleased: if (dragging) dragCard.drop()
                    onCanceled: {
                        if (dragging)
                            dragCard.cancel();
                        dragging = false;
                    }
                    Component.onDestruction: if (dragging) dragCard.cancel()
                }
                ThemedMenu {
                    id: nvrMenu
                    ThemedMenuItem { text: qsTr("Properties")
                               onTriggered: root.nvrProperties(nvrHeader.host) }
                    ThemedMenuItem { text: qsTr("Settings")
                               onTriggered: root.openSettings(nvrHeader.host.firstRow) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reconnect")
                               onTriggered: Devices.reconnect(nvrHeader.host.firstRow) }
                    ThemedMenuItem { text: qsTr("Update credentials…")
                               onTriggered: credsDialog.openFor(nvrHeader.host.firstRow) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reboot NVR")
                               enabled: !!(nvrHeader.host && nvrHeader.host.isAdmin)
                               onTriggered: Devices.reboot(nvrHeader.host.firstRow) }
                    ThemedMenuItem { text: qsTr("Remove NVR")
                               onTriggered: Devices.removeDevice(nvrHeader.host.firstRow) }
                }
            }

            delegate: Rectangle {
                id: camRow
                required property int index
                required property string name
                required property string addr
                required property string status
                required property string model
                required property string kind
                required property int hostId
                required property int channel
                // The device row; `index` is only the place in this list.
                function row() { return Devices.rowOfHostChannel(hostId, channel); }
                required property bool online
                required property int batteryPercent
                required property bool batteryCharging
                required property string problem
                required property int rotationOverride

                // A problem that needs the user's eyes (or just their patience):
                // red dot + red status, unlike plain "offline" grey.
                readonly property bool inTrouble:
                    problem === "unreachable" || problem === "auth" || problem === "locked"

                readonly property bool underNvr: kind === "nvr"
                readonly property bool hidden: underNvr && root.collapsed[hostId] === true

                width: ListView.view.width
                // Let the row grow with the system font instead of clipping the
                // name and status into each other at high font scales.
                height: hidden ? 0 : Math.max(50, rowColumn.implicitHeight + 14)
                visible: !hidden
                clip: true
                color: "transparent"

                // Cameras under an NVR hang off a thin guide line, indented.
                Rectangle {
                    visible: camRow.underNvr && !camRow.hidden
                    x: 18; y: -2; width: 1; height: parent.height + 4
                    color: Theme.border
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: camRow.underNvr ? 26 : 0
                    radius: 8
                    color: delegateArea.containsMouse ? Theme.navActive : "transparent"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: camRow.underNvr ? 38 : 12
                    anchors.rightMargin: 10
                    anchors.topMargin: 7
                    anchors.bottomMargin: 7
                    spacing: 10

                    IconImage {
                        source: "qrc:/icons/ui/nav-video.png"
                        sourceSize: Qt.size(18, 18)
                        color: camRow.online ? Theme.scopeCamera : Theme.textMuted
                        Layout.alignment: Qt.AlignVCenter
                    }
                    ColumnLayout {
                        id: rowColumn
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Text {
                                Layout.maximumWidth: Math.ceil(implicitWidth) // layouts round down; a fraction short elides
                                Layout.fillWidth: true
                                text: name
                                color: Theme.text
                                font.pixelSize: 14
                                elide: Text.ElideRight
                            }
                            // The device's address, so cameras with similar names
                            // can be told apart. Not for stream rows (a full URL
                            // may embed credentials) or NVR channels (the header
                            // shows the NVR's address).
                            Text {
                                visible: camRow.kind === "camera"
                                text: camRow.addr
                                color: Theme.textMuted
                                font.pixelSize: 11
                                Layout.alignment: Qt.AlignBaseline
                            }
                            Item { Layout.fillWidth: true }
                        }
                        Row {
                            spacing: 5
                            Rectangle {
                                width: 7; height: 7; radius: 3.5
                                anchors.verticalCenter: parent.verticalCenter
                                color: online ? Theme.online
                                     : camRow.inTrouble ? Theme.danger : Theme.textMuted
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(implicitWidth, camRow.width - 80)
                                text: camRow.underNvr ? status
                                    : (model.length > 0 ? model + " · " + status : status)
                                color: camRow.inTrouble ? Theme.dangerText : Theme.textMuted
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                    }

                    // Battery badge (battery/solar cameras only).
                    Row {
                        visible: batteryPercent >= 0
                        spacing: 3
                        Text {
                            text: batteryCharging ? "⚡" : ""
                            color: Theme.online
                            font.pixelSize: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Rectangle {
                            width: 22; height: 11; radius: 2
                            border.color: Theme.textMuted
                            color: "transparent"
                            anchors.verticalCenter: parent.verticalCenter
                            Rectangle {
                                anchors.left: parent.left
                                anchors.leftMargin: 1
                                anchors.verticalCenter: parent.verticalCenter
                                height: 7
                                width: Math.max(1, (parent.width - 2) * batteryPercent / 100)
                                radius: 1
                                color: batteryPercent > 20 ? Theme.online : Theme.danger
                            }
                            Rectangle { // terminal
                                anchors.left: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 2; height: 5; color: Theme.textMuted
                            }
                        }
                        Text {
                            text: batteryPercent + "%"
                            color: Theme.textMuted
                            font.pixelSize: 10
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
                MouseArea {
                    id: delegateArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // With a mouse any drag picks the row up (the wheel scrolls);
                    // with a finger only a sideways one, so a swipe still scrolls.
                    preventStealing: dragging || !touch

                    property real pressX: 0
                    property real pressY: 0
                    property bool touch: false
                    property bool dragging: false

                    // Left-click opens the camera full-size in Live View;
                    // right-click opens its management menu.
                    onClicked: (m) => {
                        if (dragging)   // the release that ended a drag isn't a click
                            return;
                        if (m.button === Qt.RightButton)
                            camMenu.popup();
                        else
                            root.deviceClicked(camRow.row());
                    }
                    onPressed: (m) => {
                        pressX = m.x; pressY = m.y; dragging = false;
                        touch = m.source !== Qt.MouseEventNotSynthesized;
                    }
                    onPositionChanged: (m) => {
                        if (!(m.buttons & Qt.LeftButton))
                            return;
                        if (!dragging && root.isDrag(m.x - pressX, m.y - pressY, touch)) {
                            dragging = true;
                            dragCard.pickUp(camRow.name, camRow.hostId, camRow.row());
                        }
                        if (dragging)
                            dragCard.moveTo(delegateArea, m.x, m.y);
                    }
                    onReleased: if (dragging) dragCard.drop()
                    onCanceled: {
                        if (dragging)
                            dragCard.cancel();
                        dragging = false;
                    }
                    // The rows are rebuilt when a device (re)connects.
                    Component.onDestruction: if (dragging) dragCard.cancel()
                }

                ThemedMenu {
                    id: camMenu
                    ThemedMenuItem { text: qsTr("Properties")
                               onTriggered: root.cameraProperties(camRow.row()) }
                    ThemedMenuItem { text: qsTr("Settings")
                               onTriggered: root.openSettings(camRow.row()) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reconnect")
                               onTriggered: Devices.reconnect(camRow.row()) }
                    ThemedMenuItem { text: qsTr("Update credentials…")
                               onTriggered: credsDialog.openFor(camRow.row()) }
                    ThemedMenuSeparator {}
                    // For cameras our rotation heuristics can't know (issue #3):
                    // each click turns the view another 90° — cycle until right.
                    ThemedMenuItem {
                        text: camRow.rotationOverride !== 0
                              ? qsTr("Rotate view 90° (now %1°)").arg(camRow.rotationOverride)
                              : qsTr("Rotate view 90°")
                        onTriggered: Devices.setRotationOverride(camRow.row(),
                                                                 camRow.rotationOverride + 90)
                    }
                    ThemedMenuItem {
                        visible: camRow.rotationOverride !== 0
                        height: visible ? implicitHeight : 0
                        text: qsTr("Reset rotation")
                        onTriggered: Devices.setRotationOverride(camRow.row(), 0)
                    }
                    ThemedMenuSeparator {}
                    // Standalone cameras are their own host and can be removed here;
                    // an NVR's channels are managed on the NVR (remove it whole).
                    ThemedMenuItem {
                        text: camRow.underNvr ? qsTr("Remove NVR…") : qsTr("Remove device")
                        onTriggered: Devices.removeDevice(camRow.row())
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: Devices.count === 0
                text: qsTr("No devices yet.\nClick + to add one.")
                color: Theme.textMuted
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
            }

            // ---- Reordering: a row dropped back on the list ----
            DropArea {
                id: orderDrop
                parent: list // the viewport, not the scrolling content
                anchors.fill: parent
                keys: ["reolink/camera", "reolink/host"]
                property int before: -1       // host to drop in front of; -1 = the end
                property real lineY: -1       // where that is; -1 = nowhere new

                function update(y) {
                    var t = list.dropTarget(y + list.contentY, dragCard.hostId);
                    before = t.before;
                    lineY = t.moves ? Math.max(0, Math.min(height - 2, t.y - list.contentY)) : -1;
                }
                onEntered: (drag) => {
                    if (drag.source === dragCard) // not a pane from the grid
                        update(drag.y);
                    else
                        drag.accepted = false;
                }
                onPositionChanged: (drag) => update(drag.y)
                onExited: lineY = -1
                onDropped: {
                    if (lineY >= 0)
                        // After this event: moving rebuilds the row being dragged.
                        Qt.callLater(list.moveHost, dragCard.hostId, before);
                    lineY = -1;
                }
                // Held near an edge, the list scrolls.
                Timer {
                    interval: 16
                    repeat: true
                    running: orderDrop.containsDrag
                    onTriggered: {
                        var y = orderDrop.drag.y;
                        var step = y < 24 ? -5 : y > list.height - 24 ? 5 : 0;
                        var top = list.originY;
                        var to = Math.max(top, Math.min(top + Math.max(0, list.contentHeight - list.height),
                                                        list.contentY + step));
                        if (step !== 0 && to !== list.contentY) {
                            list.contentY = to;
                            orderDrop.update(y);
                        }
                    }
                }
            }
            Rectangle {
                parent: list
                visible: orderDrop.lineY >= 0
                y: orderDrop.lineY
                width: parent.width
                height: 2
                radius: 1
                color: Theme.accent
                z: 5
            }

            function moveHost(hostId, before) {
                var y = contentY;
                Devices.moveHost(hostId, before);
                forceLayout();
                contentY = y; // the list starts over at the top
                returnToBounds();
            }

            // Where a host dropped at content height y goes. An NVR and its
            // cameras are one block: above its middle is before it, below after.
            function dropTarget(y, hostId) {
                var at = y;
                var item = null;
                // Over a header or a gap: the row under it.
                while (at < originY + contentHeight && !(item = itemAt(width / 2, at)))
                    at += 2;
                var hosts = Devices.hostIds();
                var starts = [0]; // each host's first place in the list
                for (var i = 0; i < hosts.length; i++)
                    starts.push(starts[i] + Devices.hostInfo(hosts[i]).channelCount);
                var to = hosts.length;
                if (item) {
                    to = hosts.indexOf(item.hostId);
                    var into = item.index - starts[to] + (y - Math.min(y, item.y)) / item.height;
                    if (into > (starts[to + 1] - starts[to]) / 2)
                        to++;
                }
                var from = hosts.indexOf(hostId);
                var prev = starts[to] > 0 ? itemAtIndex(starts[to] - 1) : null;
                return {
                    before: to < hosts.length ? hosts[to] : -1,
                    moves: from >= 0 && to !== from && to !== from + 1,
                    y: starts[to] === 0 ? originY : prev ? prev.y + prev.height : contentY
                };
            }
        }
    }

    // A mouse may drag a row any way; a finger only sideways (up/down scrolls).
    function isDrag(dx, dy, touch) {
        return touch ? Math.abs(dx) > Theme.dragThreshold && Math.abs(dx) > Math.abs(dy)
                     : Math.hypot(dx, dy) > Theme.dragThreshold;
    }

    // What's being dragged from the list: onto a Live View or Playback pane to
    // put that camera there, or up and down the list to reorder it. In the
    // window overlay so the list doesn't clip it, and beside the pointer so it
    // doesn't cover the line showing where it would go.
    Item {
        id: dragCard
        parent: Window.contentItem
        width: 170
        height: 40
        visible: Drag.active
        z: 100
        Drag.active: false
        // An NVR only moves in the list; a pane takes one camera.
        Drag.keys: [deviceRow >= 0 ? "reolink/camera" : "reolink/host"]
        Drag.hotSpot: Qt.point(-14, height / 2)
        property int deviceRow: -1
        property int sourcePane: -1   // not from the grid
        property int hostId: -1
        property string label: ""

        function pickUp(name, host, row) {
            label = name;
            hostId = host;
            deviceRow = row;
        }
        function moveTo(area, mx, my) {
            var p = area.mapToItem(parent, mx, my);
            x = p.x - Drag.hotSpot.x;
            y = p.y - Drag.hotSpot.y;
            Drag.active = true;
        }
        function drop() { Drag.drop(); Drag.active = false; }
        function cancel() { Drag.active = false; }

        Rectangle {
            anchors.fill: parent
            radius: Theme.radius
            color: Theme.surface
            border.color: Theme.accent
            border.width: 2
            opacity: 0.95
            Text {
                anchors.centerIn: parent
                width: parent.width - 16
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: dragCard.label
                color: Theme.text
                font.pixelSize: 12
            }
        }
    }

    // Fix a host's sign-in without removing and re-adding it — the recovery
    // path for the auth/locked states (which are never auto-retried, since
    // every rejected login burns the firmware's lockout counter).
    Dialog {
        id: credsDialog
        modal: true
        width: 360
        anchors.centerIn: Overlay.overlay
        property int targetRow: -1

        function openFor(row) {
            targetRow = row;
            var info = Devices.cameraInfo(row);
            credsUser.text = info && info.username !== undefined ? info.username : "";
            credsPassword.text = "";
            credsTitle.text = qsTr("Update credentials — %1")
                .arg(info && info.hostName ? info.hostName : (info && info.addr ? info.addr : ""));
            open();
        }

        background: Rectangle {
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius
        }
        header: Item {
            implicitHeight: 44
            Text {
                id: credsTitle
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing * 2
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing
                elide: Text.ElideRight
                color: Theme.text
                font.pixelSize: 14
                font.bold: true
            }
        }

        contentItem: ColumnLayout {
            spacing: Theme.spacing
            TextField {
                id: credsUser
                Layout.fillWidth: true
                placeholderText: qsTr("Username")
                color: Theme.text
                placeholderTextColor: Theme.textMuted
                background: Rectangle {
                    color: Theme.surfaceAlt
                    border.color: parent.activeFocus ? Theme.accent : Theme.border
                    radius: 4
                }
            }
            TextField {
                id: credsPassword
                Layout.fillWidth: true
                placeholderText: qsTr("New password (blank keeps the current one)")
                echoMode: TextInput.Password
                color: Theme.text
                placeholderTextColor: Theme.textMuted
                background: Rectangle {
                    color: Theme.surfaceAlt
                    border.color: parent.activeFocus ? Theme.accent : Theme.border
                    radius: 4
                }
            }
        }

        footer: Item {
            implicitHeight: 52
            RowLayout {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing * 2
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing
                Rectangle {
                    implicitWidth: ccLbl.implicitWidth + 26; implicitHeight: 32; radius: Theme.radius
                    color: ccHov.hovered ? Theme.surfaceAlt : "transparent"
                    border.color: Theme.border
                    Text { id: ccLbl; anchors.centerIn: parent; text: qsTr("Cancel")
                           color: Theme.text; font.pixelSize: 13 }
                    HoverHandler { id: ccHov }
                    TapHandler { onTapped: credsDialog.close() }
                }
                Rectangle {
                    implicitWidth: csLbl.implicitWidth + 26; implicitHeight: 32; radius: Theme.radius
                    color: csHov.hovered ? Theme.accent : Theme.accentDim
                    border.color: Theme.accent
                    Text { id: csLbl; anchors.centerIn: parent; text: qsTr("Save & reconnect")
                           color: Theme.text; font.pixelSize: 13 }
                    HoverHandler { id: csHov }
                    TapHandler {
                        onTapped: {
                            Devices.updateCredentials(credsDialog.targetRow,
                                                      credsUser.text, credsPassword.text);
                            credsDialog.close();
                        }
                    }
                }
            }
        }
    }
}
