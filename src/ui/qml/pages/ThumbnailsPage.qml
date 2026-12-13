import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Every clip of a month in a camera's remote storage, as the snapshot the
// camera saved with it, newest first and grouped by day. Picking one plays it
// on the Playback page; the trash icon deletes it, when this computer may.
Item {
    id: page

    property bool active: false
    signal playClip(int row, int year, int month, int day, int startSec)

    property int deviceRow: -1
    property int calYear: new Date().getFullYear()
    property int calMonth: new Date().getMonth() + 1
    property var thumbDays: []          // [{ day, clips: [{ file, snapshot, start, deletable }] }]
    property bool loading: false
    readonly property var markedDays: thumbDays.map((d) => d.day)

    readonly property string remoteFolder: (Devices.remoteStorageRevision, deviceRow >= 0)
                                           ? Devices.remoteFolderAt(deviceRow) : ""
    // Read again whenever the camera, month or storage setting changes, and
    // each time the tab is opened (new clips arrive all the time).
    readonly property string _key: deviceRow + "|" + calYear + "-" + calMonth + "|"
                                   + Devices.remoteStorageRevision + "|" + remoteFolder
    on_KeyChanged: load()
    onActiveChanged: if (active) load()
    function load() {
        if (!active)
            return;
        if (deviceRow < 0 || remoteFolder === "") {
            thumbDays = [];
            loading = false;
            return;
        }
        loading = true;
        Devices.searchNasMonthClips(deviceRow, calYear, calMonth);
    }
    function clipCount() {
        var n = 0;
        for (var i = 0; i < thumbDays.length; i++)
            n += thumbDays[i].clips.length;
        return n;
    }
    function hms(sec) {
        var h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = Math.floor(sec % 60);
        return String(h).padStart(2, "0") + ":" + String(m).padStart(2, "0") + ":"
             + String(s).padStart(2, "0");
    }
    // Shows a camera from elsewhere (keeps the month).
    function showCamera(row) {
        if (row >= 0 && row < Devices.count)
            deviceCombo.currentIndex = row;
    }

    Connections {
        target: Devices
        function onNasMonthClipsFound(row, year, month, clips) {
            if (row !== page.deviceRow || year !== page.calYear || month !== page.calMonth)
                return;
            // Newest first, grouped by day.
            var byDay = [];
            for (var i = clips.length - 1; i >= 0; i--) {
                var c = clips[i];
                if (byDay.length === 0 || byDay[byDay.length - 1].day !== c.day)
                    byDay.push({ day: c.day, clips: [] });
                byDay[byDay.length - 1].clips.push(c);
            }
            page.thumbDays = byDay;
            page.loading = false;
        }
        // A clip deleted here or on the Playback page: drop its tile.
        function onRemoteClipDeleted(row, file) {
            if (row !== page.deviceRow)
                return;
            var out = [];
            for (var i = 0; i < page.thumbDays.length; i++) {
                var kept = page.thumbDays[i].clips.filter((c) => c.file !== file);
                if (kept.length > 0)
                    out.push({ day: page.thumbDays[i].day, clips: kept });
            }
            page.thumbDays = out;
        }
    }

    ConfirmDialog {
        id: deleteDialog
        onConfirmed: (payload) => {
            var err = Devices.deleteRemoteClip(payload.row, payload.file);
            if (err !== "") {
                noticeDialog.message = err;
                noticeDialog.open();
            }
        }
    }
    NoticeDialog { id: noticeDialog; title: qsTr("Couldn't delete the recording") }
    function confirmDelete(day, clip) {
        deleteDialog.title = qsTr("Delete this recording?");
        deleteDialog.message = qsTr("%1's recording from %2 at %3 is deleted from remote storage, with its snapshot.")
            .arg(Devices.nameAt(page.deviceRow))
            .arg(Qt.formatDate(new Date(page.calYear, page.calMonth - 1, day), "MMMM d"))
            .arg(page.hms(clip.start));
        deleteDialog.detail = qsTr("This can't be undone.");
        deleteDialog.confirmLabel = qsTr("Delete");
        deleteDialog.payload = { row: page.deviceRow, file: clip.file };
        deleteDialog.open();
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                Text { text: qsTr("Camera:"); color: Theme.textSoft; font.pixelSize: 13 }
                CameraComboBox {
                    id: deviceCombo
                    Layout.preferredWidth: 240
                    onCurrentIndexChanged: page.deviceRow = currentIndex
                }
                Item { Layout.fillWidth: true }
                Text {
                    visible: page.remoteFolder !== "" && !page.loading
                    text: qsTr("Clips this month: %1").arg(page.clipCount())
                    color: Theme.textMuted
                    font.pixelSize: 12
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.paneBackground
                border.color: Theme.border

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    visible: page.thumbDays.length === 0
                    text: page.deviceRow < 0 ? qsTr("No camera")
                        : page.remoteFolder === ""
                          ? qsTr("Thumbnails come from the snapshots a camera saves to remote storage. Set %1's folder in Settings → Storage.")
                                .arg(Devices.nameAt(page.deviceRow))
                        : page.loading ? qsTr("Reading remote storage…")
                        : qsTr("No clips this month")
                    color: Theme.textMuted
                    font.pixelSize: 13
                }

                ListView {
                    id: thumbList
                    anchors.fill: parent
                    anchors.margins: 1
                    clip: true
                    model: page.thumbDays
                    spacing: 6
                    cacheBuffer: 600
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    // Scrolls to a day picked on the calendar.
                    function showDay(day) {
                        for (var i = 0; i < page.thumbDays.length; i++) {
                            if (page.thumbDays[i].day <= day) {
                                positionViewAtIndex(i, ListView.Beginning);
                                return;
                            }
                        }
                    }
                    delegate: Column {
                        id: dayBlock
                        required property var modelData
                        width: thumbList.width
                        topPadding: 8
                        spacing: 6
                        Text {
                            leftPadding: 12
                            readonly property int count: dayBlock.modelData.clips.length
                            text: Qt.formatDate(new Date(page.calYear, page.calMonth - 1,
                                                         dayBlock.modelData.day), "dddd, MMMM d")
                                  + "  (" + (count === 1 ? qsTr("1 recording")
                                                         : qsTr("%1 recordings").arg(count)) + ")"
                            color: Theme.text
                            font.pixelSize: 13
                            font.bold: true
                        }
                        Flow {
                            id: dayFlow
                            x: 12
                            width: parent.width - 24
                            spacing: 8
                            // Cells stretch to fill the row evenly.
                            readonly property int columns: Math.max(1, Math.floor((width + spacing) / (200 + spacing)))
                            readonly property real cellWidth: (width - (columns - 1) * spacing) / columns
                            Repeater {
                                model: dayBlock.modelData.clips
                                Rectangle {
                                    id: cell
                                    required property var modelData
                                    width: dayFlow.cellWidth
                                    height: width * 0.75 + 22
                                    radius: 4
                                    color: cellHover.hovered ? Theme.surfaceAlt : Theme.surface
                                    border.color: cellHover.hovered ? Theme.accent : Theme.border
                                    Image {
                                        id: cellImage
                                        x: 2; y: 2
                                        width: parent.width - 4
                                        height: width * 0.75
                                        source: cell.modelData.snapshot
                                        sourceSize.width: 400
                                        asynchronous: true
                                        fillMode: Image.PreserveAspectCrop
                                        clip: true
                                    }
                                    Text {
                                        anchors.centerIn: cellImage
                                        visible: cellImage.status !== Image.Ready
                                        text: cell.modelData.snapshot === "" ? qsTr("No picture") : ""
                                        color: Theme.textMuted
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        anchors.bottom: parent.bottom
                                        anchors.bottomMargin: 3
                                        x: 6
                                        text: "▶ " + page.hms(cell.modelData.start)
                                        color: Theme.text
                                        font.pixelSize: 12
                                    }
                                    HoverHandler { id: cellHover; cursorShape: Qt.PointingHandCursor }
                                    TapHandler {
                                        onTapped: page.playClip(page.deviceRow, page.calYear, page.calMonth,
                                                                dayBlock.modelData.day, cell.modelData.start)
                                    }
                                    // Delete: on hover, when this computer may.
                                    Rectangle {
                                        visible: cell.modelData.deletable && (cellHover.hovered || trashHover.hovered)
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: 6
                                        width: 28; height: 28; radius: Theme.radius
                                        color: trashHover.hovered ? Theme.danger : "#cc0d141b"
                                        border.color: trashHover.hovered ? Theme.danger : Theme.border
                                        IconImage {
                                            anchors.centerIn: parent
                                            source: "qrc:/icons/ui/delete.png"
                                            sourceSize: Qt.size(18, 18)
                                            color: Theme.text
                                        }
                                        HoverHandler { id: trashHover; cursorShape: Qt.PointingHandCursor }
                                        TapHandler {
                                            gesturePolicy: TapHandler.ReleaseWithinBounds
                                            onTapped: page.confirmDelete(dayBlock.modelData.day, cell.modelData)
                                        }
                                        ToolTip {
                                            visible: trashHover.hovered
                                            delay: 500
                                            y: parent.height + 6
                                            contentItem: Text { text: qsTr("Delete recording")
                                                                color: Theme.text; font.pixelSize: 11 }
                                            background: Rectangle { color: Theme.surfaceAlt
                                                                    border.color: Theme.border; radius: 4 }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                WheelScroll { flickable: thumbList }
            }
        }

        Rectangle {
            Layout.preferredWidth: 240
            Layout.fillHeight: true
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius
            MonthCalendar {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.spacing
                year: page.calYear
                month: page.calMonth
                selDay: -1
                markedDays: page.markedDays
                onMonthStepped: (y, m) => { page.calYear = y; page.calMonth = m; }
                onDateSelected: (y, m, d) => {
                    if (y !== page.calYear || m !== page.calMonth) {
                        page.calYear = y; page.calMonth = m;
                    } else {
                        thumbList.showDay(d);
                    }
                }
            }
        }
    }
}
