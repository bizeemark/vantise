#include "core/CredentialStore.h"
#include "core/Database.h"
#include "core/NasLibrary.h"
#include "device/DeviceManager.h"
#include "media/StreamPlayer.h"
#include "media/TimeStretch.h"
#include "media/ImaAdpcm.h"
#include "protocol/BaichuanTalk.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QtEndian>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtTest>

using namespace rl;

class TestNas : public QObject
{
    Q_OBJECT

    // Creates an empty file (and its folders) under dir.
    static void touch(const QTemporaryDir &dir, const QString &rel)
    {
        const QString path = dir.filePath(rel);
        QDir().mkpath(QFileInfo(path).path());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
    }

    // Length by file name, so no real video is needed.
    static double fakeProbe(const QString &path)
    {
        if (path.contains(QLatin1String("unreadable")))
            return 0;
        return path.contains(QLatin1String("235958")) ? 20 : 25;
    }

private slots:
    void parsesReolinkNames()
    {
        QString camera;
        int channel = -1;
        QDateTime start;
        QVERIFY(nas::parseClipName(QStringLiteral("Porch_00_20261210161015.mp4"), &camera,
                                   &channel, &start));
        QCOMPARE(camera, QStringLiteral("Porch"));
        QCOMPARE(channel, 0);
        QCOMPARE(start, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));

        // Underscores inside the camera's name stay part of it.
        QVERIFY(nas::parseClipName(QStringLiteral("Front_Door_01_20260102030405.MP4"), &camera,
                                   &channel));
        QCOMPARE(camera, QStringLiteral("Front_Door"));
        QCOMPARE(channel, 1);

        QVERIFY(!nas::parseClipName(QStringLiteral("Porch_00_20261210161019.jpg")));
        QVERIFY(!nas::parseClipName(QStringLiteral("Porch_00_2026121016.mp4")));
        QVERIFY(!nas::parseClipName(QStringLiteral("Porch_00_20261340161015.mp4"))); // month 13
        QVERIFY(!nas::parseClipName(QStringLiteral("notes.mp4")));
    }

    void normalizesNames()
    {
        QCOMPARE(nas::normalizeName(QStringLiteral("Front Door")),
                 nas::normalizeName(QStringLiteral("front_door")));
        QCOMPARE(nas::normalizeName(QStringLiteral("Porch")), QStringLiteral("porch"));
    }

    void findsCameraFolders()
    {
        QTemporaryDir dir;
        touch(dir, "porch/2026/12/10/Porch_00_20261210161015.mp4");
        // Folder named differently from the camera: matched by its clips.
        touch(dir, "cam2/2026/12/09/Driveway_00_20261209070001.mp4");
        touch(dir, "cam2/2025/01/01/Driveway_00_20250101000000.mp4");
        QDir().mkpath(dir.filePath("empty"));

        QCOMPARE(nas::cameraFolder(dir.path(), "Porch"), dir.filePath("porch"));
        QCOMPARE(nas::cameraFolder(dir.path(), "porch"), dir.filePath("porch"));
        QCOMPARE(nas::cameraFolder(dir.path(), "Driveway"), dir.filePath("cam2"));
        QCOMPARE(nas::cameraFolder(dir.path(), "Garage"), QString());
        QCOMPARE(nas::cameraFolder(QString(), "Porch"), QString());

        // A camera's own folder chosen as the root.
        QCOMPARE(nas::cameraFolder(dir.filePath("porch"), "Porch"), dir.filePath("porch"));
        QCOMPARE(nas::cameraFolder(dir.filePath("porch"), "Driveway"), QString());
    }

    void listsADaysClips()
    {
        QTemporaryDir dir;
        touch(dir, "porch/2026/12/10/Porch_00_20261210161015.mp4");
        touch(dir, "porch/2026/12/10/Porch_00_20261210155746.mp4");
        touch(dir, "porch/2026/12/10/Porch_00_20261210161019.jpg");   // snapshot: ignored
        // Not Reolink's form, but a time is in the name: read as clips too.
        touch(dir, "porch/2026/12/10/Porch_00_20261210203301_unreadable.mp4");
        touch(dir, "porch/2026/12/10/Porch_00_20261210220000unreadable.mp4");
        touch(dir, "porch/2026/12/10/Porch_00_2026121022.mp4");        // no time: skipped
        touch(dir, "porch/2026/12/09/Porch_00_20261209235958.mp4");   // crosses midnight
        touch(dir, "porch/2026/12/09/Porch_00_20261209120000.mp4");   // the day before only
        touch(dir, "porch/2026/12/11/Porch_00_20261211000500.mp4");   // the next day

        const auto clips = nas::clipsForDay(dir.filePath("porch"), QDate(2026, 12, 10), fakeProbe);
        QCOMPARE(clips.size(), 5);
        QCOMPARE(clips[0].start, QDateTime(QDate(2026, 12, 9), QTime(23, 59, 58)));
        QCOMPARE(clips[0].duration, 20.0);
        QCOMPARE(clips[1].start, QDateTime(QDate(2026, 12, 10), QTime(15, 57, 46)));
        QCOMPARE(clips[2].start, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));
        QCOMPARE(clips[2].end(), QDateTime(QDate(2026, 12, 10), QTime(16, 10, 40)));
        QVERIFY(clips[2].path.endsWith("porch/2026/12/10/Porch_00_20261210161015.mp4"));
        // The snapshot taken 4 s in belongs to that clip; the others have none.
        QVERIFY(clips[2].snapshot.endsWith("porch/2026/12/10/Porch_00_20261210161019.jpg"));
        QVERIFY(clips[1].snapshot.isEmpty());
        QVERIFY(clips[0].snapshot.isEmpty());

        // The day before still has its midnight clip.
        const auto before = nas::clipsForDay(dir.filePath("porch"), QDate(2026, 12, 9), fakeProbe);
        QCOMPARE(before.size(), 2);
    }

    // Each clip gets the first snapshot taken during it, never the next clip's.
    void matchesSnapshotsToClips()
    {
        QTemporaryDir dir;
        touch(dir, "cam/2026/12/10/Porch_00_20261210080000.mp4");
        touch(dir, "cam/2026/12/10/Porch_00_20261210080004.jpg");
        touch(dir, "cam/2026/12/10/Porch_00_20261210080030.mp4");
        touch(dir, "cam/2026/12/10/Porch_00_20261210080034.jpg");
        touch(dir, "cam/2026/12/10/Porch_00_20261210090000.mp4"); // no snapshot
        touch(dir, "cam/2026/12/10/Porch_00_20261210093000.jpg"); // no clip
        const auto clips = nas::clipsForDay(dir.filePath("cam"), QDate(2026, 12, 10), fakeProbe);
        QCOMPARE(clips.size(), 3);
        QVERIFY(clips[0].snapshot.endsWith("080004.jpg"));
        QVERIFY(clips[1].snapshot.endsWith("080034.jpg"));
        QVERIFY(clips[2].snapshot.isEmpty());
    }

    void listsAMonthsClips()
    {
        QTemporaryDir dir;
        touch(dir, "cam/2026/12/10/Porch_00_20261210161015.mp4");
        touch(dir, "cam/2026/12/10/Porch_00_20261210161019.jpg");
        touch(dir, "cam/2026/12/02/Porch_00_20261202070000.mp4");
        touch(dir, "cam/2026/11/30/Porch_00_20261130120000.mp4");
        const auto clips = nas::clipsInMonth(dir.filePath("cam"), 2026, 12);
        QCOMPARE(clips.size(), 2);
        QCOMPARE(clips[0].start, QDateTime(QDate(2026, 12, 2), QTime(7, 0)));
        QVERIFY(clips[0].snapshot.isEmpty());
        QCOMPARE(clips[1].start, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));
        QVERIFY(clips[1].snapshot.endsWith("161019.jpg"));
        QCOMPARE(clips[1].duration, 0.0);
    }

    void unreadableLengthFallsBack()
    {
        QTemporaryDir dir;
        touch(dir, "unreadable/2026/12/10/Porch_00_20261210161015.mp4");
        const auto clips = nas::clipsForDay(dir.filePath("unreadable"), QDate(2026, 12, 10),
                                            fakeProbe);
        QCOMPARE(clips.size(), 1);
        QCOMPARE(clips[0].duration, nas::kFallbackDuration);
    }

    void listsDaysOfAMonth()
    {
        QTemporaryDir dir;
        touch(dir, "porch/2026/12/09/Porch_00_20261209081203.mp4");
        touch(dir, "porch/2026/12/10/Porch_00_20261210161015.mp4");
        touch(dir, "porch/2026/12/11/Porch_00_20261211161019.jpg"); // snapshot only
        touch(dir, "porch/2026/11/30/Porch_00_20261130120000.mp4");
        QCOMPARE(nas::daysWithClips(dir.filePath("porch"), 2026, 12), (QList<int>{9, 10}));
        QCOMPARE(nas::daysWithClips(dir.filePath("porch"), 2026, 11), (QList<int>{30}));
        QCOMPARE(nas::daysWithClips(dir.filePath("porch"), 2026, 10), QList<int>());
    }

    void expandsLayouts()
    {
        const QDate d(2026, 12, 3);
        QCOMPARE(nas::expandLayout(nas::kReolinkLayout, d), QStringLiteral("2026/12/03"));
        QCOMPARE(nas::expandLayout("{YYYY}/{mon}/{DD}", d), QStringLiteral("2026/dec/03"));
        QCOMPARE(nas::expandLayout("/{YY}-{M}-{D}/", d), QStringLiteral("26-12-3"));
        QCOMPARE(nas::expandLayout("{Mon} {MON} {month} {Month} {MONTH}", d),
                 QStringLiteral("Dec DEC december December DECEMBER"));
        QCOMPARE(nas::expandLayout("{YYYY}{MM}{DD}/{HH}", d, 7), QStringLiteral("20261203/07"));
        QVERIFY(nas::validLayout(""));
        QVERIFY(nas::validLayout("{YYYY}/{mon}/{DD}"));
        QVERIFY(!nas::validLayout("{YEAR}/{MM}"));
        QVERIFY(!nas::validLayout("{YYYY/{MM}"));
        QVERIFY(!nas::validLayout("../{YYYY}"));
        QCOMPARE(nas::dayFolders("/c", d, "{YYYY}/{MM}/{DD}/{HH}").size(), 24);
        QCOMPARE(nas::dayFolders("/c", d, ""), QStringList{"/c"});
    }

    void readsLooseClipNames()
    {
        QDateTime t;
        QVERIFY(nas::clipStart("Porch_00_20261210161015.mp4", &t));
        QCOMPARE(t, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));
        QVERIFY(nas::clipStart("cam1_20261210_161015.mp4", &t));
        QCOMPARE(t, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));
        QVERIFY(nas::clipStart("Front 2026-12-10 16-10-15.MP4", &t));
        QCOMPARE(t, QDateTime(QDate(2026, 12, 10), QTime(16, 10, 15)));
        QVERIFY(!nas::clipStart("Porch_00_20261210161015.jpg", &t));
        QVERIFY(!nas::clipStart("notes.mp4", &t));
    }

    void readsCustomLayouts()
    {
        QTemporaryDir dir;
        // Month names, and a month folder shared by its days.
        touch(dir, "porch/2026/dec/13/Porch_00_20261213153000.mp4");
        touch(dir, "porch/2026/dec/13/Porch_00_20261213153004.jpg");
        touch(dir, "porch/2026/dec/12/Porch_00_20261212235950.mp4");
        touch(dir, "month/2026-12/a_20261213_090000.mp4");
        touch(dir, "month/2026-12/a_20261214_090000.mp4");
        const QString named = "{YYYY}/{mon}/{DD}";
        const auto clips = nas::clipsForDay(dir.filePath("porch"), QDate(2026, 12, 13), fakeProbe,
                                            named);
        QCOMPARE(clips.size(), 2); // the one from 23:59:50 runs past midnight
        QVERIFY(clips[1].snapshot.endsWith("153004.jpg"));
        QCOMPARE(nas::daysWithClips(dir.filePath("porch"), 2026, 12, named),
                 (QList<int>{12, 13}));
        QCOMPARE(nas::clipsOn(dir.filePath("month"), QDate(2026, 12, 13), "{YYYY}-{MM}").size(), 1);
        QCOMPARE(nas::clipsInMonth(dir.filePath("month"), 2026, 12, "{YYYY}-{MM}").size(), 2);
        QCOMPARE(nas::daysWithClips(dir.filePath("month"), 2026, 12, "{YYYY}-{MM}"),
                 (QList<int>{13, 14}));
        // A folder holding several cameras' folders, or the camera's own.
        QCOMPARE(nas::resolveFolder(dir.path(), "Porch"), dir.filePath("porch"));
        QCOMPARE(nas::resolveFolder(dir.filePath("month"), "Garage"), dir.filePath("month"));
        QCOMPARE(nas::resolveFolder(dir.filePath("missing"), "Porch"), QString());
    }

    // A camera's remote storage setting, and deleting a clip from it: only a
    // clip inside that camera's folder, with its snapshot.
    void deletesRemoteClips()
    {
        QTemporaryDir dir;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.filePath("conf"));
        touch(dir, "share/porch/2026/12/13/Porch_00_20261213153000.mp4");
        touch(dir, "share/porch/2026/12/13/Porch_00_20261213153004.jpg");
        touch(dir, "share/porch/2026/12/13/Porch_00_20261213160000.mp4");
        touch(dir, "share/garage/2026/12/13/Garage_00_20261213153000.mp4");
        touch(dir, "elsewhere/Porch_00_20261213153000.mp4");
        {
            Database db(dir.filePath("t.db"), QStringLiteral("test_nas_delete"));
            QVERIFY(db.open());
            HostRecord h;
            h.kind = QStringLiteral("stream");
            h.name = QStringLiteral("Porch");
            h.addr = dir.filePath("share/porch/2026/12/13/Porch_00_20261213160000.mp4");
            db.addHost(h);
            CredentialStore creds;
            DeviceManager devices(&db, &creds);
            QCOMPARE(devices.rowCount(), 1);
            QVERIFY(devices.remoteFolderAt(0).isEmpty());
            devices.setRemoteFolderAt(0, dir.filePath("share")); // the cameras' parent folder
            QCOMPARE(devices.remoteFolderAt(0), dir.filePath("share"));
            QCOMPARE(devices.remoteLayoutAt(0), QString::fromLatin1(nas::kReolinkLayout));

            QSignalSpy deleted(&devices, &DeviceManager::remoteClipDeleted);
            // Another camera's clip, and one outside the folder: refused.
            QVERIFY(!devices.deleteRemoteClip(0, dir.filePath("share/garage/2026/12/13/Garage_00_20261213153000.mp4")).isEmpty());
            QVERIFY(!devices.deleteRemoteClip(0, dir.filePath("elsewhere/Porch_00_20261213153000.mp4")).isEmpty());
            QVERIFY(!devices.deleteRemoteClip(0, dir.filePath("share/porch/../garage/2026/12/13/Garage_00_20261213153000.mp4")).isEmpty());
            QVERIFY(QFile::exists(dir.filePath("share/garage/2026/12/13/Garage_00_20261213153000.mp4")));
            QCOMPARE(deleted.count(), 0);

            const QString clip = dir.filePath("share/porch/2026/12/13/Porch_00_20261213153000.mp4");
            QCOMPARE(devices.deleteRemoteClip(0, clip), QString());
            QVERIFY(!QFile::exists(clip));
            QVERIFY(!QFile::exists(dir.filePath("share/porch/2026/12/13/Porch_00_20261213153004.jpg")));
            QVERIFY(QFile::exists(dir.filePath("share/porch/2026/12/13/Porch_00_20261213160000.mp4")));
            QCOMPARE(deleted.count(), 1);
        }
    }

    // Sped-up sound is shorter by the speed and keeps its pitch: a 440 Hz
    // tone stays 440 Hz (counted by its upward zero crossings).
    void stretchesAudioKeepingPitch()
    {
        const int rate = 48000;
        const int frames = rate * 4; // 4 s, stereo
        std::vector<float> tone(static_cast<size_t>(frames) * 2);
        for (int i = 0; i < frames; ++i)
            tone[size_t(i) * 2] = tone[size_t(i) * 2 + 1] =
                0.5f * float(std::sin(2 * M_PI * 440.0 * i / rate));
        for (double speed : {2.0, 4.0, 16.0}) {
            TimeStretch ts;
            ts.configure(rate, 2);
            std::vector<float> out;
            // Fed in 1024-frame pieces, as decoded audio arrives.
            for (int at = 0; at < frames; at += 1024)
                ts.process(tone.data() + size_t(at) * 2, qMin(1024, frames - at), speed, out);
            const double seconds = double(out.size() / 2) / rate;
            QVERIFY2(qAbs(seconds - 4.0 / speed) < 0.06 + 0.03 * speed,
                     qPrintable(QString("%1x: %2 s").arg(speed).arg(seconds)));
            int crossings = 0;
            float peak = 0, step = 0;
            for (size_t i = 2; i < out.size(); i += 2) {
                if (out[i - 2] < 0 && out[i] >= 0)
                    ++crossings;
                peak = qMax(peak, qAbs(out[i]));
                step = qMax(step, qAbs(out[i] - out[i - 2]));
            }
            // No clicks where windows join: the tone moves at most ~0.03 a sample.
            QVERIFY2(step < 0.08f, qPrintable(QString("%1x: jump %2").arg(speed).arg(step)));
            const double hz = crossings / seconds;
            QVERIFY2(qAbs(hz - 440) < 15, qPrintable(QString("%1x: %2 Hz").arg(speed).arg(hz)));
            QVERIFY2(peak > 0.4f && peak < 0.6f, qPrintable(QString("%1x: peak %2").arg(speed).arg(peak)));
        }
    }

    // Two-way talk's audio: IMA ADPCM blocks that decode back to the sound
    // sent, in the frame Reolink cameras take (as verified on a doorbell).
    void encodesTalkAudio()
    {
        const int perBlock = 1025; // lengthPerEncoder 1024
        std::vector<int16_t> tone(perBlock * 4);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = int16_t(12000 * std::sin(2 * M_PI * 440.0 * double(i) / 16000));
        adpcm::Encoder enc;
        std::vector<int16_t> back;
        for (int b = 0; b < 4; ++b) {
            const QByteArray block = enc.encodeBlock(&tone[size_t(b) * perBlock], perBlock);
            QCOMPARE(block.size(), 4 + 512);
            adpcm::decodeBlock(block, back);
            const QByteArray frame = adpcm::talkFrame(block);
            QCOMPARE(frame.size(), 12 + 516 + 4);                    // padded to 8
            QCOMPARE(frame.left(4), QByteArray("01wb"));
            QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 4), quint16(520));
            QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 6), quint16(520));
            QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 8), quint16(0x0100));
            QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 10), quint16(256));
        }
        QCOMPARE(back.size(), tone.size());
        double err = 0, sig = 0;
        for (size_t i = perBlock; i < tone.size(); ++i) { // after the step settles
            err += double(back[i] - tone[i]) * (back[i] - tone[i]);
            sig += double(tone[i]) * tone[i];
        }
        QVERIFY2(10 * std::log10(sig / err) > 20, "ADPCM round trip too noisy");
        const QByteArray cfg = BaichuanTalk::talkConfigXml(0, "FDX", "followVideoStream", 16000, 1024);
        QVERIFY(cfg.contains("<TalkConfig version=\"1.1\">"));
        QVERIFY(cfg.contains("<audioType>adpcm</audioType>"));
        QVERIFY(cfg.contains("<lengthPerEncoder>1024</lengthPerEncoder>"));
    }

    // The real FFmpeg probe, against a real clip when the sample set is around.
    void probesARealClip()
    {
        const QString sample = QStringLiteral(VANTISE_SAMPLES_DIR)
            + "/porch/2026/12/10/Porch_00_20261210161015.mp4";
        if (!QFile::exists(sample))
            QSKIP("sample recordings not present");
        QCOMPARE(qRound(nas::probeDuration(sample)), 25);
        QCOMPARE(nas::probeDuration(QStringLiteral("/nonexistent/clip.mp4")), 0.0);
    }

    // A clip started partway in shows the asked-for moment first, not the
    // keyframe before it. The test clip's brightness is 20 x its time in
    // seconds, with keyframes 5 s apart, so starting at 7 s must show ~140
    // (the keyframe at 5 s would show 100).
    void playerStartsAtTheOffset()
    {
        const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (ffmpeg.isEmpty())
            QSKIP("ffmpeg not installed");
        QTemporaryDir dir;
        const QString clip = dir.filePath("ramp.mp4");
        QProcess p;
        p.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
                         "color=c=black:s=64x64:r=10:d=12,geq=lum='20*T':cb=128:cr=128",
                         "-c:v", "libx264", "-g", "50", "-keyint_min", "50", "-sc_threshold", "0",
                         "-qp", "0", "-pix_fmt", "yuv420p", clip});
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitCode(), 0);

        QVideoSink sink;
        int firstLuma = -1;
        connect(&sink, &QVideoSink::videoFrameChanged, this, [&](const QVideoFrame &f) {
            if (firstLuma >= 0 || !f.isValid())
                return;
            QVideoFrame frame(f);
            if (frame.map(QVideoFrame::ReadOnly)) {
                firstLuma = frame.bits(0)[32 * frame.bytesPerLine(0) + 32];
                frame.unmap();
            }
        });
        StreamPlayer player;
        player.setVideoSink(&sink);
        player.setStartOffset(7);
        player.setSource(clip);
        player.start();
        QTRY_VERIFY_WITH_TIMEOUT(firstLuma >= 0, 10000);
        // The position reported is the frame on screen's, in the file's time.
        const double pos = player.position();
        player.stop();
        QVERIFY2(qAbs(firstLuma - 140) <= 6, qPrintable(QString::number(firstLuma)));
        QVERIFY2(pos >= 6.9 && pos <= 7.6, qPrintable(QString::number(pos)));
    }
};

QTEST_MAIN(TestNas)
#include "test_nas.moc"
