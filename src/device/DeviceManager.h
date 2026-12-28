#pragma once

#include "core/CredentialStore.h"
#include "core/Database.h"
#include "protocol/ReolinkApi.h"
// Not forward-declared on purpose — see the note by the other forward
// declarations below.
#include "media/StreamPlayer.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QFutureSynchronizer>
#include <QHash>
#include <QSet>
#include <QSize>
#include <QSortFilterProxyModel>
#include <QTimer>
#include <QMutex>

#include <functional>
#include <memory>

namespace rl {
// These two are only ever held behind pointers in private members and never
// appear in a signal/slot/Q_INVOKABLE signature, so moc needs nothing from
// them and a forward declaration is right.
//
// StreamPlayer is different and is INCLUDED above: it appears as a pointer
// parameter of Q_INVOKABLE methods, so moc instantiates Qt's metatype traits
// for rl::StreamPlayer* in its own translation unit. Qt decides
// IsPointerToTypeDerivedFromQObject by overload resolution against QObject*,
// which silently answers "false" for an incomplete type and "true" once the
// class is visible — so the same template specialisation had different values
// in the moc TU than in the TUs that include StreamPlayer.h. That is an ODR
// violation (GCC 16 reports it as -Wsfinae-incomplete) and it left the
// registered metatype without its PointerToQObject flag.
class BaichuanClient;
class BaichuanTalk;
class MicCapture;
class NativePtzLink;
class ReolinkHttpClient;
}

namespace rl {

class DeviceManager;

// The devices in the user's order (dragged in the sidebar), for lists that
// show them. Rows everywhere else stay DeviceManager's own, which reordering
// leaves alone: streams, searches and open pages all hold on to a row.
class DeviceOrderModel : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    explicit DeviceOrderModel(DeviceManager *devices);

protected:
    bool lessThan(const QModelIndex &a, const QModelIndex &b) const override;

private:
    DeviceManager *m_devices;
};

// The device tree behind the sidebar: hosts from the database, exposed to QML.
// Adding a camera/NVR validates it over the HTTP-CGI API on a worker thread
// (Login + GetDevInfo + GetEnc) and fills in name/model/codec. Credentials live
// in the keyring; the in-memory copy (loaded on a worker thread) lets liveUrl()
// build RTSP URLs without blocking the GUI thread on DBus.
class DeviceManager : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    // The same devices in the user's order. Its row numbers are its own: get a
    // device row with rowOfHostChannel().
    Q_PROPERTY(QAbstractItemModel *ordered READ ordered CONSTANT)
    // Bumps whenever a camera's remote storage folder or layout changes.
    Q_PROPERTY(int remoteStorageRevision READ remoteStorageRevision NOTIFY remoteStorageChanged)
    // Bumps whenever a device's onboard storage becomes known (onboardStorageAt).
    Q_PROPERTY(int onboardStorageRevision READ onboardStorageRevision NOTIFY onboardStorageChanged)
    // Two-way talk: the camera row being talked to (-1 = none), and how far
    // it has got: "" (off), "connecting" or "talking".
    Q_PROPERTY(int talkRow READ talkRow NOTIFY talkChanged)
    Q_PROPERTY(QString talkState READ talkState NOTIFY talkChanged)
    // The microphone's loudness while talking, 0..1.
    Q_PROPERTY(double micLevel READ micLevel NOTIFY micLevelChanged)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        AddrRole,
        KindRole,
        ModelRole,
        OnlineRole,
        StatusRole,
        HostIdRole,
        HasPtzRole,
        HasPtzPresetRole,
        HasZoomRole,
        HasAudioRole,
        HasSirenRole,
        HasLightRole,
        LightOnRole,
        LightTypeRole,
        HasLightBrightnessRole,
        HasBatteryRole,
        HasTalkRole,
        IsAdminRole,
        BatteryPercentRole,
        BatteryChargingRole,
        ChannelRole,
        ProblemRole,
        RotationRole,
        TransportRole,
    };

    DeviceManager(Database *db, CredentialStore *credentials, QObject *parent = nullptr);
    ~DeviceManager() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Camera/NVR by IP or hostname. Validates asynchronously; the row appears
    // immediately with status "connecting…".
    // Probe a device WITHOUT persisting anything: the Add Device dialog calls
    // this first so a typo'd address or rejected password becomes an inline
    // error instead of a phantom "connecting…" row. Result via testDeviceResult.
    Q_INVOKABLE void testDevice(const QString &addr, const QString &username,
                                const QString &password, bool https, int port);
    // User-driven revalidation of a host (sidebar "Reconnect").
    Q_INVOKABLE void reconnect(int row);
    // Fix a host's credentials in place (sidebar "Update credentials…"): stores
    // the new username/password and revalidates. Empty password keeps the stored
    // one (username-only fix).
    Q_INVOKABLE void updateCredentials(int row, const QString &username,
                                       const QString &password);
    // Manual view-rotation correction for a camera (degrees, multiples of 90),
    // persisted per hostId:channel. For streams whose rotation our heuristics
    // can't know (hub-attached doorbells and the like) — issue #3.
    Q_INVOKABLE void setRotationOverride(int row, int degrees);

    Q_INVOKABLE void addDevice(const QString &addr, const QString &username,
                               const QString &password, bool https = true, int port = 0);
    // Direct stream URL (rtsp://…, file …) — testing and generic-RTSP escape hatch.
    // Any embedded credentials are stripped to the keyring, not persisted in the DB.
    Q_INVOKABLE void addStreamUrl(const QString &name, const QString &url);
    Q_INVOKABLE void removeDevice(int row);

    // Playable URL for a device row; empty when credentials aren't loaded yet.
    Q_INVOKABLE QString liveUrl(int row, bool mainStream = true);

    // GetEnc-declared display size for a channel's main/sub stream (e.g. main
    // 7680x2160). Lets StreamPlayer detect a transmitted-rotated stream by
    // comparing this against the decoded frame size. Invalid if not yet primed.
    Q_INVOKABLE QSize declaredSize(int row, bool mainStream) const;
    Q_INVOKABLE QString nameAt(int row) const;
    Q_INVOKABLE QString transportAt(int row) const
    {
        return row >= 0 && row < m_entries.size() ? m_entries.at(row).rec.transport : QString();
    }
    Q_INVOKABLE int rowOfHost(qint64 hostId) const { return rowForHostId(hostId); }
    // The exact camera row for a host+channel (an NVR shares a host across cameras).
    Q_INVOKABLE int rowOfHostChannel(qint64 hostId, int channel) const
    {
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries.at(i).rec.id == hostId && m_entries.at(i).channel == channel)
                return i;
        return rowForHostId(hostId);
    }
    Q_INVOKABLE bool isAdminAt(int row) const
    {
        return row >= 0 && row < m_entries.size() && m_entries.at(row).isAdmin;
    }
    // This camera's channel index on its host (0 for a standalone camera; the NVR
    // channel for a fanned-out one). Lets QML target a live action (siren, etc.) at
    // the correct camera instead of a hardcoded channel 0.
    Q_INVOKABLE int channelOf(int row) const
    {
        return (row >= 0 && row < m_entries.size()) ? m_entries.at(row).channel : 0;
    }

    // Host-level summary (an NVR or a standalone camera), keyed by hostId — feeds
    // the sidebar's NVR header and the NVR properties dialog. Keys: name, kind,
    // model, addr, port, https, username, online, channelCount, onlineCount,
    // isAdmin, firstRow, transport.
    Q_INVOKABLE QVariantMap hostInfo(qint64 hostId) const;
    // Per-camera summary for the camera properties dialog. Keys: name, hostName,
    // hostId, channel, kind, model, codec, mainSize, subSize, uid, online, isAdmin,
    // and cap* booleans (ptz/zoom/audio/siren/light/lightBrightness/battery/talk),
    // plus lightOn, effective lightType, and raw reportedLightType. capLight is
    // true only for positively established physical visible illumination.
    Q_INVOKABLE QVariantMap cameraInfo(int row) const;
    // Distinct host ids (NVRs and standalone cameras) in the user's order.
    Q_INVOKABLE QVariantList hostIds() const;
    QAbstractItemModel *ordered() const { return m_ordered; }
    // Device rows in the user's order.
    Q_INVOKABLE QVariantList orderedRows() const;
    // Move a host (an NVR with all its cameras) to before another one, or to
    // the end (-1), and remember the order.
    Q_INVOKABLE void moveHost(qint64 hostId, qint64 beforeHostId);
    // Where a host sorts; ones not placed yet (just added) go last.
    int hostRank(qint64 hostId) const
    {
        const int i = m_hostOrder.indexOf(hostId);
        return i < 0 ? m_hostOrder.size() : i;
    }

    // Live controls (channel 0). Fire-and-forget on the worker pool.
    Q_INVOKABLE void ptzMove(int row, const QString &op, int speed = 32);
    Q_INVOKABLE void ptzStop(int row);
    Q_INVOKABLE void ptzPreset(int row, int presetId);
    // Everything the PTZ panel shows, read in one pass: GetZoomFocus (positions and
    // ranges), GetPtzPreset, GetPtzPatrol, GetPtzGuard and GetAiCfg.
    // Emits ptzStateLoaded(row, { cmd: value }); commands the device refuses are
    // left out. fetchZoomFocus re-reads just the lens positions after a move.
    Q_INVOKABLE void fetchPtzState(int row);
    Q_INVOKABLE void fetchZoomFocus(int row);
    // what: "zoom" | "focus"; pos within GetZoomFocus's range.
    Q_INVOKABLE void ptzZoomFocusTo(int row, const QString &what, int pos);
    // One-shot auto focus: zoom one step and back, which makes the camera run its
    // own autofocus. Reports ptzCommandDone("AutoFocus").
    Q_INVOKABLE void ptzAutoFocus(int row);
    // 3D positioning: pan, tilt and zoom so the box at (left, top), w x h, fills
    // the view; all fractions (0..1) of the frame of the stream being shown
    // (mainStream = HD). w = h = 0 centres the camera on (left, top).
    Q_INVOKABLE void ptz3D(int row, double left, double top, double w, double h, int speed,
                           bool mainStream);
    Q_INVOKABLE void ptzPatrol(int row, int patrolId, bool start);
    // Save the current position as preset presetId, or delete it (and its thumbnail).
    Q_INVOKABLE void ptzPresetSave(int row, int presetId, const QString &name);
    Q_INVOKABLE void ptzPresetDelete(int row, int presetId);
    // Where this app keeps a preset's thumbnail (the camera doesn't store one).
    Q_INVOKABLE QString ptzPresetImagePath(int row, int presetId) const;
    // cmdStr "toPos" goes to the guard point, "setPos" saves the current position.
    Q_INVOKABLE void ptzGuard(int row, const QString &cmdStr);
    Q_INVOKABLE void ptzGuardOptions(int row, bool enable, int timeoutSecs);
    // SetAiCfg with just these fields (bSmartTrack, trackType, aiStopBackTime...).
    Q_INVOKABLE void setAiTracking(int row, const QVariantMap &fields);
    // Capture a JPEG snapshot; emits snapshotSaved/snapshotFailed.
    Q_INVOKABLE void snapshot(int row);
    // Quiet snapshot for an event thumbnail: fetches a Snap JPEG, downscales it,
    // writes it under Paths::thumbnailsDir(), and emits eventThumbnailReady with
    // the caller's cookie (no snapshotSaved toast). Silent no-op on failure.
    void captureEventThumbnail(qint64 hostId, int channel, qint64 eventId);

    // Playback: search a day's recordings (emits recordingsFound with a list of
    // {start,end,type,name} where start/end are seconds into the day), and build
    // a playable URL for a recording file handle.
    Q_INVOKABLE void searchRecordings(int row, int year, int month, int day);
    // Just the days of a month that have recordings (recordingDaysFound), for
    // the calendar. Web-interface devices only: over Baichuan no month query is
    // known, so nothing is emitted and the calendar keeps the days it has seen.
    Q_INVOKABLE void searchRecordingDays(int row, int year, int month);
    // The day's detections from the device's own index (Baichuan alarm search):
    // reports alarmEventsFound with [{ start, end, kinds }], seconds into the day.
    Q_INVOKABLE void searchAlarmEvents(int row, int year, int month, int day);
    // Remote storage: a folder on this computer (a mounted NAS share, any
    // directory) where a camera's clips are, set per camera (hostId:channel)
    // in Settings → Storage. `folder` may be the camera's own folder or one
    // holding several cameras' folders (the one named after the camera is
    // used). `layout` is how the folders under it are named by date (see
    // core/NasLibrary.h; "" = Reolink's {YYYY}/{MM}/{DD}).
    int remoteStorageRevision() const { return m_remoteRevision; }
    Q_INVOKABLE QString remoteFolderAt(int row);
    Q_INVOKABLE void setRemoteFolderAt(int row, const QString &folder);
    Q_INVOKABLE QString remoteLayoutAt(int row);
    Q_INVOKABLE void setRemoteLayoutAt(int row, const QString &layout);
    Q_INVOKABLE bool hasRemoteStorageAt(int row) { return !remoteFolderAt(row).isEmpty(); }
    // Whether the camera (or its NVR) has onboard storage to play from: 1 a
    // drive or SD card, 0 none, -1 not known yet. Remembered per host across
    // runs; probeOnboardStorage asks the device again (GetHddInfo) and emits
    // onboardStorageChanged once it knows. A stream URL has none.
    int onboardStorageRevision() const { return m_onboardRevision; }
    Q_INVOKABLE int onboardStorageAt(int row) const;
    Q_INVOKABLE void probeOnboardStorage(int row);

    // Two-way talk: this computer's microphone to the camera's speaker
    // (protocol/BaichuanTalk). One camera at a time; starting another ends
    // the first. talkFailed says why it couldn't start or stopped early.
    int talkRow() const { return m_talkRow; }
    QString talkState() const { return m_talkState; }
    double micLevel() const;
    Q_INVOKABLE void startTalk(int row);
    Q_INVOKABLE void stopTalk();
    // Reolink's layout, and an example path for a layout ("" if it isn't valid).
    Q_INVOKABLE QString reolinkLayout() const;
    Q_INVOKABLE QString remoteLayoutExample(int row, const QString &layout) const;
    // Looks for the camera's clips over the last 31 days with its folder and
    // layout: reports remoteStorageChecked(row, folder used, clip count,
    // newest clip's start or an invalid date, problem or "").
    Q_INVOKABLE void checkRemoteStorage(int row);
    // Playback from the camera's remote storage. searchNasRecordings reports
    // through recordingsFound like searchRecordings, each segment also
    // carrying `file` (the clip's path) and `fileStart` (the clip's start,
    // seconds into the day; negative for one that began the day before), or
    // recordingsFailed when the camera has no remote storage folder.
    Q_INVOKABLE void searchNasRecordings(int row, int year, int month, int day);
    // The month's days that have remote clips (recordingDaysFound).
    Q_INVOKABLE void searchNasRecordingDays(int row, int year, int month);
    // Every remote clip of a month for the thumbnail view (nasMonthClipsFound):
    // [{ file, snapshot, day, start, deletable }] oldest first, start in
    // seconds into its day. (Segments from searchNasRecordings carry
    // `deletable` too: whether this computer may delete the clip's file.)
    Q_INVOKABLE void searchNasMonthClips(int row, int year, int month);
    // Deletes a remote clip and the snapshot saved with it. Only files inside
    // the camera's own remote storage folder; "" on success, else why not.
    // Emits remoteClipDeleted on success.
    Q_INVOKABLE QString deleteRemoteClip(int row, const QString &file);
    // Playable HTTP-FLV URL for a recording starting at startEpoch (Unix seconds).
    Q_INVOKABLE QString playbackUrl(int row, qint64 startEpoch, bool mainStream = false);
    // Full-resolution (main-stream) playback: download the clip covering
    // [startEpoch, startEpoch+durationSecs] to a local file, then emit hdClipReady
    // with its path (the file is playable/seekable locally, unlike the FLV path).
    Q_INVOKABLE void requestHdClip(int row, qint64 startEpoch, int durationSecs = 15);
    // Save a main-stream clip covering [startEpoch, +durationSecs] into
    // ~/Videos/Reolink with a friendly name. Emits clipExported/clipExportFailed.
    Q_INVOKABLE void exportClip(int row, qint64 startEpoch, int durationSecs);
    // Save [startEpoch, endEpoch) (up to a day) as one MP4 in ~/Videos/Reolink,
    // pulled over Baichuan playback and stream-copied (no re-encode), across
    // recording files. mainStream picks HD or SD. `folder` overrides the save
    // location (empty = ~/Videos/Reolink). One export at a time; emits
    // clipExportProgress while running, then clipExported or clipExportFailed.
    // Returns false, emitting nothing, when an export is already running.
    // recordedSecs: seconds recorded inside the range, from the recording
    // list (0 = unknown); startEpoch should be the first recorded moment.
    Q_INVOKABLE bool exportRange(int row, qint64 startEpoch, qint64 endEpoch, bool mainStream,
                                 const QString &folder = QString(), int recordedSecs = 0);
    // Where exports go when no folder is chosen.
    Q_INVOKABLE QString defaultExportFolder() const;
    // Stop the running export; what was saved so far is kept.
    Q_INVOKABLE void cancelExport();

    // Native (Baichuan/TCP 9000) recorded playback: stream the recording from
    // startEpoch straight into `player` — realtime, frame-accurate, full HEVC main.
    Q_INVOKABLE void startBaichuanPlayback(int row, qint64 startEpoch, rl::StreamPlayer *player,
                                           bool mainStream = true);
    // Native LIVE view over Baichuan (cmd 3 Preview), for the maximized pane's HD
    // stream. The NVR's RTSP output for 8K duo main streams is itself corrupt
    // (verified: raw ffmpeg -c copy captures carry invalid NALUs), so HD live must
    // go over Baichuan — the transport the official clients use. The NVR only
    // allows ~1 concurrent Baichuan session; callers fall back to RTSP on error.
    Q_INVOKABLE void startBaichuanLive(int row, rl::StreamPlayer *player,
                                       bool mainStream = true);
    // Seek the active Baichuan playback (same row) to a new instant in place — no
    // reconnect. Returns false if there's no live session for `row` (caller should
    // then startBaichuanPlayback instead).
    Q_INVOKABLE bool seekBaichuanPlayback(int row, qint64 startEpoch);
    // True while that seek is still waiting for its first frame (the picture
    // still shows the old position).
    Q_INVOKABLE bool baichuanPlaybackSeeking(int row) const;

    // Settings: fetch a batch of Get* commands (emits settingsLoaded with a map
    // of cmd -> value) and apply one Set* command (emits settingApplied).
    Q_INVOKABLE void fetchSettings(int row, const QStringList &getCommands);
    Q_INVOKABLE void applySetting(int row, const QString &setCommand, const QVariantMap &param);
    // Toggle a positively-capable camera's controllable visible light on<->off.
    // Reads GetWhiteLed first, then writes ONLY {channel,state}, leaving
    // brightness/mode/schedule/AI behavior untouched. Generic GetWhiteLed support
    // alone never authorizes this write.
    Q_INVOKABLE void toggleLight(int row);
    // Change illumination intensity without rewriting on/off state, mode,
    // schedules, or AI-trigger configuration. Native Baichuan task RMW first,
    // HTTP WhiteLed partial write as compatibility fallback.
    Q_INVOKABLE void setLightBrightness(int row, int brightness);
    Q_INVOKABLE void reboot(int row);

    // Alert-action config (push / email / ftp enable) over the native Baichuan
    // protocol (TCP 9000). The NVR's HTTP-CGI 502s on these commands under load,
    // but the app-native BC transport the official clients use is reliable.
    // fetchAlerts reads the current enables (emits alertsLoaded with keys
    // ok/push/email/ftp, each 0/1 or -1); setAlertEnable toggles one over BC and
    // emits settingApplied(kind, ...). kind = "push" | "email" | "ftp".
    Q_INVOKABLE void fetchAlerts(int row);
    Q_INVOKABLE void setAlertEnable(int row, const QString &kind, bool enable);

    // Whether this camera's Push Notifications action is enabled, from a cache
    // warmed shortly after startup and updated whenever alerts are read/toggled.
    // Gates desktop notifications for new detections; unknown => treated enabled.
    bool pushEnabledFor(qint64 hostId, int channel) const;

    // Motion-detection zone (grid mask) helpers. The device stores the zone as a
    // base64 <valueTable> in the MdAlarm config: one bit per cell (1 = detect),
    // row-major over columns x rows. mdZoneBits decodes it to a '0'/'1' string of
    // `cells` chars for the editor; mdZoneTable re-encodes a bit string to the
    // base64 the device expects (write it back via writeBcConfig(row, 46, 47, ...)).
    Q_INVOKABLE QString mdZoneBits(const QString &valueTable, int cells) const;
    Q_INVOKABLE QString mdZoneTable(const QString &bits) const;

    // Generic settings over Baichuan: read a command's config into a flat
    // { tag: value } map (emits bcConfigLoaded), and read-modify-write leaf tags
    // (emits settingApplied("Set<setCmd>", ...)). reqBody is the optional GET
    // request XML some commands need (e.g. AI detection selects an ai_type).
    // These bypass the 502-prone HTTP-CGI, like the official apps.
    Q_INVOKABLE void fetchBcConfig(int row, int cmdId, const QString &reqBody = QString());
    // Weekly recording schedule (BC cmd 81/82): per-type 168-char '0'/'1'
    // tables (7 days x 24 hours). fetchRecSchedule emits recScheduleLoaded with
    // { enable, <type>: table } (types e.g. Normal/MD/people/vehicle/dog_cat);
    // writeRecSchedule RMWs one type's table (emits settingApplied).
    Q_INVOKABLE void fetchRecSchedule(int row);
    Q_INVOKABLE void writeRecSchedule(int row, const QString &type, const QString &table);
    // The host's network services (HTTP, HTTPS, RTSP, RTMP, ONVIF) over
    // Baichuan cmd 37, which every device answers, HTTP turned off or not.
    // Emits portsLoaded(row, { http: {enable, port}, https: …, … }).
    Q_INVOKABLE void fetchPorts(int row);
    // Switch one service on or off (cmd 36, host-level). service is http,
    // https, rtsp, rtmp or onvif. Emits settingApplied(row, "SetNetPort", …)
    // and then portsLoaded with the device's new state.
    Q_INVOKABLE void setPortEnabled(int row, const QString &service, bool enable);
    Q_INVOKABLE void writeBcConfig(int row, int getCmd, int setCmd, const QVariantMap &changes,
                                   const QString &reqBody = QString());

signals:
    void countChanged();
    void orderChanged();
    void deviceError(const QString &addr, const QString &message);
    // Outcome of testDevice. problem is "", "transport", "auth", "locked" or
    // "protocol" so the dialog can phrase the failure usefully.
    void testDeviceResult(bool ok, const QString &message, const QString &name,
                          const QString &model, const QString &problem);
    void snapshotSaved(int row, const QString &path);
    void snapshotFailed(int row, const QString &error);
    void recordingsFound(int row, const QVariantList &segments);
    void recordingDaysFound(int row, int year, int month, const QVariantList &days);
    void recordingsFailed(int row, const QString &error);
    void nasMonthClipsFound(int row, int year, int month, const QVariantList &clips);
    void remoteStorageChanged();
    void onboardStorageChanged();
    void talkChanged();
    void micLevelChanged();
    void talkFailed(int row, const QString &error);
    void remoteClipDeleted(int row, const QString &file);
    void remoteStorageChecked(int row, const QString &folder, int clips, const QDateTime &newest,
                              const QString &problem);
    void alarmEventsFound(int row, int year, int month, int day, const QVariantList &events);
    void alarmEventsFailed(int row, int year, int month, int day, const QString &error);
    void hdClipReady(int row, const QString &localPath, qint64 startEpoch);
    void hdClipFailed(int row, const QString &error);
    void clipExported(int row, const QString &path);
    void clipExportFailed(int row, const QString &error);
    void clipExportProgress(int row, double fraction);
    void settingsLoaded(int row, const QVariantMap &values);
    void ptzStateLoaded(int row, const QVariantMap &values);
    // Outcome of a PTZ write (preset save/delete, guard, patrol, tracking, 3D...).
    void ptzCommandDone(int row, const QString &command, bool ok, const QString &error);
    void settingsFailed(int row, const QString &error);
    void settingStarted(int row, const QString &command);
    void settingApplied(int row, const QString &command, bool ok, const QString &error);
    void alertsLoaded(int row, const QVariantMap &values);
    void bcConfigLoaded(int row, int cmdId, const QVariantMap &values);
    void bcSettingsLoaded(int row, int cmdId, bool ok, bool transport, bool protocol,
                          int status, const QVariantMap &fields,
                          const QVariantMap &unknownFields);
    void recScheduleLoaded(int row, const QVariantMap &values);
    // Emitted on each detection 0->1 transition (feeds the event inbox).
    void detectionEvent(qint64 hostId, int channel, const QString &type, const QString &camera);
    // A quiet event-thumbnail capture finished (path is a local JPEG).
    void eventThumbnailReady(qint64 eventId, const QString &path);
    // A camera (channel >= 0) or a whole host (channel == -1) changed
    // connectivity. name is the camera/host display name.
    void connectivityChanged(qint64 hostId, int channel, const QString &name, bool online);
    // Once per host, ever: an NVR was reached with HTTP/RTSP turned off.
    void limitedNvrNotice(const QString &nvrName);
    void portsLoaded(int row, const QVariantMap &ports);
    // Once per run: a password couldn't be saved to, or read from, the system
    // keyring (issue #49). reason is the keyring's own message.
    void keyringProblem(const QString &reason);

private slots:
    void pollDetections();

private:
    // One model row = one camera. A standalone camera is a host with a single
    // channel (0); an NVR fans out into one Entry per online channel, all sharing
    // the same host connection (hostId, addr, credentials, client).
    // Why a host isn't online. Drives both the sidebar visuals and the retry
    // policy: Unreachable is auto-retried with backoff (device off, wrong IP,
    // network down — retrying is free); Auth/Locked are NEVER auto-retried,
    // because each rejected login burns the firmware's lockout counter.
    enum class Problem { None, Connecting, Unreachable, Auth, Locked, Protocol };

    // Logging (Settings → This PC → General → Log): device state changes and
    // every failure the UI is told about, from this model's own signals, so
    // no call site has to remember to log.
    void installLogHooks();
    void logStateChanges(int first, int last);
    QString logLabel(int row) const;
    QHash<QString, QString> m_loggedState; // "host/channel" -> last logged state

    struct Entry {
        HostRecord rec;    // host connection (shared across an NVR's channels)
        int channel = 0;   // channel index on the host
        QString chanName;  // camera name for this channel
        bool online = false;
        QString status;
        Problem problem = Problem::Connecting; // until first validation lands
        int rotationOverride = 0;              // user view-rotation fix (degrees CW)
        QString mainCodec = QStringLiteral("h264"); // sub stream is always h264
        QSize mainSize;                             // GetEnc-declared main resolution
        QSize subSize;                              // GetEnc-declared sub resolution
        QString uid;                                // per-camera UID (Baichuan playback)
        QString password;                           // in-memory only (keyring at rest)
        bool primed = false;                        // password loaded?
        api::ChannelCaps caps;                      // this channel's capabilities
        int lightState = -1;                        // -1 unknown, 0 off, 1 on
        bool talk = false;                          // channel supports two-way audio
        bool isAdmin = false;                       // logged-in user may edit settings
        api::BatteryInfo battery;                   // battery/solar state (if any)
        // Seconds to add to a wall-clock epoch to get the NVR's playback reference
        // clock (PlaybackTime − StartTime), learned from the last recording search.
        // The HTTP-FLV playback endpoint seeks by this reference, not wall-clock.
        qint64 playbackOffsetSecs = 0;
        // Recording file boundaries (wall-clock start,end epochs) from the last
        // search. FLV playback must start on a boundary and use `seek` for the
        // offset into the file, so a scrub is snapped to the containing file.
        QVector<std::pair<qint64, qint64>> recordingFiles;
        // Persistent authenticated client for the host, shared by its channels.
        std::shared_ptr<ReolinkHttpClient> client;
    };

    // One camera's validated state (channel within a host).
    struct ChannelResult {
        int channel = 0;
        QString name;
        bool online = false;
        QString codec; // empty = unknown; the stream is probed instead of assumed
        QSize mainSize; // GetEnc-declared main/sub resolution (for rotation detection)
        QSize subSize;
        QString uid;
        api::ChannelCaps caps;
        int lightState = -1; // -1 unknown, 0 off, 1 on
    };

    // Outcome of a worker-thread validation, applied back on the GUI thread.
    struct Validation {
        bool online = false;
        QString status;
        Problem problem = Problem::Unreachable;
        QString hostName; // device/NVR name from GetDevInfo
        QString model;
        int channelNum = 0;
        // Baichuan-only NVR whose HTTP (80/443) or RTSP (554) port is closed:
        // no HTTP abilities, so PTZ and two-way audio controls are missing.
        bool portsLimited = false;
        bool isAdmin = false;
        bool talk = false;
        QString password;
        api::BatteryInfo battery;
        std::shared_ptr<ReolinkHttpClient> client;
        QVector<ChannelResult> channels; // one per camera to show
    };

    // Runs on a worker: loads the password from the keyring (or stores newPassword
    // first), logs in, fetches device info + encoding + abilities, updates the row
    // on the GUI thread. storeNew persists newPassword to the keyring first.
    void validateAsync(qint64 hostId, const QString &newPassword = QString(),
                       bool storeNew = false);
    int rowForHostId(qint64 hostId) const;
    void warmPushCache();   // fetch each camera's push state once, staggered
    void applyConnectivity(qint64 hostId, bool transportOk, const QHash<int, bool> &chanOnline);
    // Shared body of startBaichuanPlayback/startBaichuanLive (startEpoch<=0 = live).
    void startBaichuan(int row, qint64 startEpoch, rl::StreamPlayer *player, bool mainStream);
    // A wall-clock epoch as Baichuan by-time playback (cmd 143) wants it for this row.
    qint64 baichuanPlaybackEpoch(int row, qint64 epoch) const;
    std::shared_ptr<std::atomic<bool>> m_exportCancel; // set while an export runs
    void applyValidation(qint64 hostId, const Validation &v);
    void postValidation(qint64 hostId, const Validation &v); // marshals to GUI thread
    void postKeyringProblem(const QString &reason);           // marshals to GUI thread
    bool m_keyringProblemShown = false;
    std::shared_ptr<ReolinkHttpClient> clientFor(int row);
    // PTZ goes over the native protocol first (TCP 9000, one session kept
    // open per device) and falls back to HTTP for devices that have it
    // (issue #65: an E1 has only the native protocol).
    // The device's native PTZ session; null for a stream or before login.
    std::shared_ptr<NativePtzLink> ptzLinkFor(int row);
    // The HTTP client to fall back on; null when the device is native-only.
    std::shared_ptr<ReolinkHttpClient> ptzHttpFor(int row);
    // Run job off the GUI thread: on the native session's thread, in order
    // with the device's other PTZ jobs (link null when there's no session).
    void runPtzJob(int row, std::function<void(NativePtzLink *link)> job);
    // An HTTP-only PTZ Set*/PtzCtrl command (patrol, preset save/delete, AI
    // tracking: no known native form); reports ptzCommandDone.
    void runPtzCommand(int row, const QString &label, const Json &command);
    // A native-only PTZ command (3D positioning, home options); reports ptzCommandDone.
    void runBaichuanPtzCommand(int row, const QString &label, quint32 cmdId,
                               const QByteArray &body);
    QHash<qint64, std::shared_ptr<NativePtzLink>> m_ptzLinks; // by host id

    Database *m_db;
    CredentialStore *m_credentials;
    QVector<Entry> m_entries;
    // Remote storage: QSettings group for a row's camera ("" if none).
    QString remoteKey(int row) const;
    int m_remoteRevision = 0;
    int m_onboardRevision = 0;
    // Two-way talk (DeviceManagerTalk.cpp).
    void setTalk(int row, const QString &state);
    std::shared_ptr<BaichuanTalk> m_talk;
    MicCapture *m_mic = nullptr;
    int m_talkRow = -1;
    QString m_talkState;
    int m_talkGeneration = 0;
    QSet<qint64> m_onboardProbed;    // hosts asked this run (one at a time)
    bool m_remoteMigrated = false;   // copied the old single NAS folder to a camera
    QFutureSynchronizer<void> m_pending; // drains in-flight validations at teardown
    // PtzCtrl moves and stops for one camera go out one at a time and only the
    // newest unsent one is kept. A joystick sends many updates; with a task per
    // command a stop could overtake an older move and leave the camera running.
    // Keyed by (host id, channel); one worker at a time drains `pending`.
    struct PtzMotion {
        QMutex mutex;
        QString op;              // next move ("Stop" included) to send
        int speed = 0;
        bool hasPending = false;
        bool sending = false;    // a worker is draining this camera's queue
    };
    QHash<QPair<qint64, int>, std::shared_ptr<PtzMotion>> m_ptzMotion;
    void sendPtzMotion(int row, const QString &op, int speed);

    QTimer m_pollTimer;
    // Keyed by "hostId:channel" so each NVR camera is tracked independently.
    QHash<QString, api::DetectionState> m_lastDetection; // for 0->1 edge detection
    QHash<QString, bool> m_pollInFlight;                 // avoid overlapping polls
    QHash<int, int> m_pushEnabled;  // row -> push enable (1/0/-1) for notif gating
    QHash<qint64, int> m_hostFails; // consecutive poll transport failures per host
    QMutex m_bcWriteMutex;
    bool m_pushWarmed = false;      // one-time warm of the push cache after priming

    // Auto-retry of Unreachable hosts, driven by the poll tick. Backoff doubles
    // 15s -> 300s cap; cleared on success or when the failure is Auth/Locked
    // (those wait for the user — see Problem).
    QHash<qint64, QDateTime> m_nextRetryAt;
    QHash<qint64, int> m_retryDelaySecs;
    QSet<qint64> m_validating;      // hosts with a validation in flight

    // The in-flight Baichuan playback session, so a scrub can seek it in place.
    // Weak: the StreamPlayer owns the client's lifetime.
    std::weak_ptr<BaichuanClient> m_playbackClient;
    int m_playbackRow = -1;

    QVector<qint64> m_hostOrder;    // the user's order, by host id
    DeviceOrderModel *m_ordered = nullptr;
};

} // namespace rl
