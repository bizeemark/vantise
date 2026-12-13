// DeviceManager's remote storage: a camera's clips read from a folder on this
// computer (a mounted NAS share or any directory), set per camera.
#include "DeviceManager.h"

#include "core/Log.h"
#include "core/NasLibrary.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSettings>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {
// Snapshots go to QML as file URLs, so paths with spaces or '#' load.
QString snapshotUrl(const QString &path)
{
    return path.isEmpty() ? QString() : QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}
// Whether this computer may delete the files in a folder (a share mounted or
// granted read-only may not), remembered per folder during one listing.
bool canDeleteIn(const QString &folder, QHash<QString, bool> &cache)
{
    auto it = cache.constFind(folder);
    if (it == cache.constEnd())
        it = cache.insert(folder, QFileInfo(folder).isWritable());
    return *it;
}

const QString kFolder = QStringLiteral("folder");
const QString kLayout = QStringLiteral("layout");
} // namespace

QString DeviceManager::remoteKey(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    return QStringLiteral("remoteStorage/%1_%2").arg(e.rec.id).arg(e.channel);
}

QString DeviceManager::remoteFolderAt(int row)
{
    const QString key = remoteKey(row);
    if (key.isEmpty())
        return {};
    QSettings settings;
    settings.beginGroup(key);
    if (settings.contains(kFolder))
        return settings.value(kFolder).toString();
    // Before remote storage was set per camera, Playback had one NAS folder
    // holding every camera's folder: each camera starts out with it.
    const QString legacy = QSettings().value(QStringLiteral("playback/nasFolder")).toString();
    if (legacy.isEmpty())
        return {};
    settings.setValue(kFolder, legacy);
    m_remoteMigrated = true;
    return legacy;
}

void DeviceManager::setRemoteFolderAt(int row, const QString &folder)
{
    const QString key = remoteKey(row);
    if (key.isEmpty() || remoteFolderAt(row) == folder)
        return;
    QSettings().setValue(key + QStringLiteral("/") + kFolder, folder);
    qCInfo(lcCore).noquote() << "remote storage:" << logLabel(row) << "folder"
                             << (folder.isEmpty() ? QStringLiteral("(none)") : folder);
    ++m_remoteRevision;
    emit remoteStorageChanged();
}

QString DeviceManager::remoteLayoutAt(int row)
{
    const QString key = remoteKey(row);
    const QString layout = key.isEmpty() ? QString()
                           : QSettings().value(key + QStringLiteral("/") + kLayout).toString();
    return layout.isEmpty() || !nas::validLayout(layout) ? reolinkLayout() : layout;
}

void DeviceManager::setRemoteLayoutAt(int row, const QString &layout)
{
    const QString key = remoteKey(row);
    QString l = layout.trimmed();
    if (key.isEmpty() || !nas::validLayout(l))
        return;
    if (l == reolinkLayout())
        l.clear(); // stored as "the default"
    if (QSettings().value(key + QStringLiteral("/") + kLayout).toString() == l)
        return;
    QSettings().setValue(key + QStringLiteral("/") + kLayout, l);
    qCInfo(lcCore).noquote() << "remote storage:" << logLabel(row) << "layout"
                             << (l.isEmpty() ? reolinkLayout() : l);
    ++m_remoteRevision;
    emit remoteStorageChanged();
}

QString DeviceManager::reolinkLayout() const
{
    return QString::fromLatin1(nas::kReolinkLayout);
}

QString DeviceManager::remoteLayoutExample(int row, const QString &layout) const
{
    if (!nas::validLayout(layout))
        return {};
    // A Reolink-style name, at a fixed moment so the example reads the same
    // each time: the 13th of December, 3:30 PM.
    QString name = nameAt(row).simplified().replace(QLatin1Char(' '), QLatin1Char('_'));
    if (name.isEmpty())
        name = QStringLiteral("Camera");
    const QDateTime at(QDate(QDate::currentDate().year(), 12, 13), QTime(15, 30));
    const QString file = QStringLiteral("%1_00_%2.mp4")
                             .arg(name, at.toString(QStringLiteral("yyyyMMddHHmmss")));
    const QString folders = nas::expandLayout(layout, at.date(), at.time().hour());
    return folders.isEmpty() ? file : folders + QLatin1Char('/') + file;
}

void DeviceManager::checkRemoteStorage(int row)
{
    const QString camera = nameAt(row);
    const QString folder = remoteFolderAt(row);
    const QString layout = remoteLayoutAt(row);
    if (camera.isEmpty() || folder.isEmpty())
        return;
    m_pending.addFuture(QtConcurrent::run([this, row, camera, folder, layout] {
        QString used = nas::resolveFolder(folder, camera);
        QString problem;
        int count = 0;
        QDateTime newest;
        if (used.isEmpty()) {
            problem = tr("Can't open %1. Is the share mounted?").arg(folder);
        } else {
            const QDate today = QDate::currentDate();
            for (int d = 0; d < 31; ++d) {
                const QVector<nas::Clip> clips = nas::clipsOn(used, today.addDays(-d), layout);
                count += clips.size();
                if (!clips.isEmpty() && !newest.isValid())
                    newest = clips.last().start;
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, row, used, count, newest, problem] {
                emit remoteStorageChecked(row, used, count, newest, problem);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::searchNasRecordings(int row, int year, int month, int day)
{
    const QDate date(year, month, day);
    const QString camera = nameAt(row);
    const QString root = remoteFolderAt(row);
    const QString layout = remoteLayoutAt(row);
    if (camera.isEmpty() || !date.isValid()) {
        emit recordingsFailed(row, tr("device not ready"));
        return;
    }
    // Listing a share and reading each clip's length can take a moment over
    // the network: off the GUI thread.
    if (root.isEmpty()) {
        emit recordingsFailed(row, tr("No remote storage set for %1 (Settings → Storage)")
                                       .arg(camera));
        return;
    }
    m_pending.addFuture(QtConcurrent::run([this, row, root, layout, date, camera] {
        const QString folder = nas::resolveFolder(root, camera);
        QVariantList segments;
        QString error;
        if (folder.isEmpty()) {
            error = tr("Can't open %1").arg(root);
        } else {
            const QDateTime dayStart(date, QTime(0, 0));
            QHash<QString, bool> writable;
            for (const nas::Clip &c : nas::clipsForDay(folder, date, nas::probeDuration, layout)) {
                const qint64 from = dayStart.secsTo(c.start);
                const qint64 to = dayStart.secsTo(c.end());
                segments.append(QVariantMap{
                    {QStringLiteral("start"), qMax<qint64>(0, from)},
                    {QStringLiteral("end"), qMin<qint64>(86399, to)},
                    // Clips are saved on detection, so they draw as events.
                    {QStringLiteral("type"), QStringLiteral("alarm")},
                    {QStringLiteral("name"), QFileInfo(c.path).fileName()},
                    {QStringLiteral("file"), c.path},
                    {QStringLiteral("fileStart"), from},
                    {QStringLiteral("snapshot"), snapshotUrl(c.snapshot)},
                    {QStringLiteral("deletable"),
                     canDeleteIn(QFileInfo(c.path).absolutePath(), writable)},
                });
            }
            qCInfo(lcCore).noquote() << "nas:" << segments.size() << "clips for" << camera
                                     << "on" << date.toString(Qt::ISODate) << "in" << folder;
        }
        QMetaObject::invokeMethod(
            this,
            [this, row, segments, error] {
                if (error.isEmpty())
                    emit recordingsFound(row, segments);
                else
                    emit recordingsFailed(row, error);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::searchNasRecordingDays(int row, int year, int month)
{
    const QString camera = nameAt(row);
    const QString root = remoteFolderAt(row);
    const QString layout = remoteLayoutAt(row);
    if (camera.isEmpty())
        return;
    m_pending.addFuture(QtConcurrent::run([this, row, root, layout, year, month, camera] {
        QVariantList days;
        for (int d : nas::daysWithClips(nas::resolveFolder(root, camera), year, month, layout))
            days.append(d);
        QMetaObject::invokeMethod(
            this, [this, row, year, month, days] { emit recordingDaysFound(row, year, month, days); },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::searchNasMonthClips(int row, int year, int month)
{
    const QString camera = nameAt(row);
    const QString root = remoteFolderAt(row);
    const QString layout = remoteLayoutAt(row);
    if (camera.isEmpty())
        return;
    m_pending.addFuture(QtConcurrent::run([this, row, root, layout, year, month, camera] {
        QVariantList clips;
        QHash<QString, bool> writable;
        for (const nas::Clip &c :
             nas::clipsInMonth(nas::resolveFolder(root, camera), year, month, layout)) {
            clips.append(QVariantMap{
                {QStringLiteral("file"), c.path},
                {QStringLiteral("snapshot"), snapshotUrl(c.snapshot)},
                {QStringLiteral("day"), c.start.date().day()},
                {QStringLiteral("start"), QTime(0, 0).secsTo(c.start.time())},
                {QStringLiteral("deletable"),
                 canDeleteIn(QFileInfo(c.path).absolutePath(), writable)},
            });
        }
        QMetaObject::invokeMethod(
            this,
            [this, row, year, month, clips] { emit nasMonthClipsFound(row, year, month, clips); },
            Qt::QueuedConnection);
    }));
}

QString DeviceManager::deleteRemoteClip(int row, const QString &file)
{
    const QString folder = nas::resolveFolder(remoteFolderAt(row), nameAt(row));
    if (folder.isEmpty())
        return tr("The remote storage folder can't be opened.");
    // Only a clip inside this camera's folder, whatever path QML hands over.
    const QString root = QDir(folder).canonicalPath() + QLatin1Char('/');
    const QFileInfo info(file);
    const QString path = info.canonicalFilePath();
    QDateTime start;
    if (path.isEmpty() || !path.startsWith(root) || !nas::clipStart(info.fileName(), &start))
        return tr("That recording isn't in %1's remote storage.").arg(nameAt(row));
    if (!QFileInfo(info.absolutePath()).isWritable())
        return tr("This computer can only read %1.").arg(info.absolutePath());
    // Its snapshot, found the way the listing found it.
    QString snapshot;
    for (const nas::Clip &c : nas::clipsOn(info.absolutePath(), start.date(), QString()))
        if (QFileInfo(c.path).canonicalFilePath() == path)
            snapshot = c.snapshot;
    QFile clip(path);
    if (!clip.remove())
        return clip.errorString();
    if (!snapshot.isEmpty())
        QFile::remove(snapshot);
    qCInfo(lcCore).noquote() << "remote storage: deleted" << path
                             << (snapshot.isEmpty() ? QString() : QStringLiteral("and ") + snapshot);
    emit remoteClipDeleted(row, file);
    return {};
}

} // namespace rl
