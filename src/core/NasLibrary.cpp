#include "NasLibrary.h"

#include "core/Log.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
}

namespace rl::nas {

namespace {

const QRegularExpression &clipPattern()
{
    // Name, two-digit channel, 14-digit local start time.
    static const QRegularExpression re(
        QStringLiteral("^(.+)_(\\d{2})_(\\d{14})\\.mp4$"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

// Any date and time in a name: 20261213153000, 20261213_153000,
// 2026-12-13_15-30-00, 2026-12-13T15:30:00, …
const QRegularExpression &looseTimePattern()
{
    static const QRegularExpression re(QStringLiteral(
        "(?<!\\d)(\\d{4})[-_.]?(\\d{2})[-_.]?(\\d{2})[_T. -]?(\\d{2})[-_:.]?(\\d{2})[-_:.]?(\\d{2})(?!\\d)"));
    return re;
}

// The time written in a file name (without its extension): Reolink's
// <Name>_<NN>_<YYYYMMDDHHMMSS> first, else the first date and time in it.
bool timeInName(const QString &baseName, QDateTime *out)
{
    static const QRegularExpression reolink(QStringLiteral("^.+_\\d{2}_(\\d{14})$"));
    QRegularExpressionMatch m = reolink.match(baseName);
    if (m.hasMatch()) {
        const QDateTime t = QDateTime::fromString(m.captured(1), QStringLiteral("yyyyMMddHHmmss"));
        if (t.isValid()) {
            *out = t;
            return true;
        }
    }
    QRegularExpressionMatchIterator it = looseTimePattern().globalMatch(baseName);
    while (it.hasNext()) {
        m = it.next();
        const QDate d(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
        const QTime t(m.captured(4).toInt(), m.captured(5).toInt(), m.captured(6).toInt());
        if (d.isValid() && t.isValid()) {
            *out = QDateTime(d, t);
            return true;
        }
    }
    return false;
}

QString stripLayout(const QString &layout)
{
    QString l = layout.trimmed();
    while (l.startsWith(QLatin1Char('/')))
        l.remove(0, 1);
    while (l.endsWith(QLatin1Char('/')))
        l.chop(1);
    return l;
}

bool hasHour(const QString &layout)
{
    return layout.contains(QLatin1String("{HH}")) || layout.contains(QLatin1String("{H}"));
}

QStringList clipFiles(const QString &folder)
{
    return QDir(folder).entryList({QStringLiteral("*.mp4"), QStringLiteral("*.MP4")},
                                  QDir::Files | QDir::Readable, QDir::Name);
}

// Folders in first-seen order without repeats (a month folder is shared by
// all of the month's days).
QStringList unique(const QStringList &folders)
{
    QStringList out;
    for (const QString &f : folders)
        if (!out.contains(f))
            out.append(f);
    return out;
}

struct Snapshot {
    QDateTime taken;
    QString path;
};

// A day folder's snapshots, oldest first.
QVector<Snapshot> snapshotsIn(const QString &folder)
{
    QVector<Snapshot> out;
    const QStringList files = QDir(folder).entryList(
        {QStringLiteral("*.jpg"), QStringLiteral("*.JPG"), QStringLiteral("*.jpeg")},
        QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &f : files) {
        QDateTime t;
        if (timeInName(QFileInfo(f).completeBaseName(), &t))
            out.append({t, QDir(folder).filePath(f)});
    }
    std::sort(out.begin(), out.end(),
              [](const Snapshot &a, const Snapshot &b) { return a.taken < b.taken; });
    return out;
}

// The snapshot taken for a clip: the first one from just before its start up
// to its end (cameras take it a few seconds in), or within a minute of the
// start when the length isn't known.
QString snapshotFor(const Clip &clip, const QVector<Snapshot> &snaps)
{
    const QDateTime from = clip.start.addSecs(-2);
    const QDateTime to = clip.duration > 0 ? clip.end() : clip.start.addSecs(60);
    for (const Snapshot &s : snaps) {
        if (s.taken > to)
            break;
        if (s.taken >= from)
            return s.path;
    }
    return {};
}

// Folders named by number only (2026, 12, 09), newest first.
QStringList numberedDirs(const QString &folder)
{
    static const QRegularExpression digits(QStringLiteral("^\\d+$"));
    QStringList out = QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)
                          .filter(digits);
    std::reverse(out.begin(), out.end());
    return out;
}

// The camera name on the newest clip in a camera folder, normalized; empty
// when the folder holds no clips in the year/month/day layout. Only walks
// the newest branch that has a clip, so a large archive costs a few listings.
QString newestClipCamera(const QString &folder)
{
    for (const QString &y : numberedDirs(folder)) {
        const QString yp = QDir(folder).filePath(y);
        for (const QString &m : numberedDirs(yp)) {
            const QString mp = QDir(yp).filePath(m);
            for (const QString &d : numberedDirs(mp)) {
                for (const QString &f : clipFiles(QDir(mp).filePath(d))) {
                    QString camera;
                    if (parseClipName(f, &camera))
                        return normalizeName(camera);
                }
            }
        }
    }
    return {};
}

} // namespace

bool parseClipName(const QString &fileName, QString *camera, int *channel, QDateTime *start)
{
    const QRegularExpressionMatch m = clipPattern().match(fileName);
    if (!m.hasMatch())
        return false;
    const QDateTime t = QDateTime::fromString(m.captured(3), QStringLiteral("yyyyMMddHHmmss"));
    if (!t.isValid())
        return false;
    if (camera)
        *camera = m.captured(1);
    if (channel)
        *channel = m.captured(2).toInt();
    if (start)
        *start = t;
    return true;
}

bool clipStart(const QString &fileName, QDateTime *start)
{
    if (!fileName.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive))
        return false;
    QDateTime t;
    if (!timeInName(fileName.left(fileName.size() - 4), &t))
        return false;
    if (start)
        *start = t;
    return true;
}

QString expandLayout(const QString &layout, const QDate &day, int hour)
{
    static const char *const shortNames[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                             "jul", "aug", "sep", "oct", "nov", "dec"};
    static const char *const longNames[] = {"january", "february", "march",     "april",
                                            "may",     "june",     "july",      "august",
                                            "september", "october", "november", "december"};
    const auto pad = [](int n, int width) {
        return QStringLiteral("%1").arg(n, width, 10, QLatin1Char('0'));
    };
    const auto title = [](QString s) {
        if (!s.isEmpty())
            s[0] = s[0].toUpper();
        return s;
    };
    const QString mon = QLatin1String(shortNames[day.month() - 1]);
    const QString month = QLatin1String(longNames[day.month() - 1]);
    QString out = stripLayout(layout);
    out.replace(QLatin1String("{YYYY}"), pad(day.year(), 4))
        .replace(QLatin1String("{YY}"), pad(day.year() % 100, 2))
        .replace(QLatin1String("{MM}"), pad(day.month(), 2))
        .replace(QLatin1String("{M}"), QString::number(day.month()))
        .replace(QLatin1String("{mon}"), mon)
        .replace(QLatin1String("{Mon}"), title(mon))
        .replace(QLatin1String("{MON}"), mon.toUpper())
        .replace(QLatin1String("{month}"), month)
        .replace(QLatin1String("{Month}"), title(month))
        .replace(QLatin1String("{MONTH}"), month.toUpper())
        .replace(QLatin1String("{DD}"), pad(day.day(), 2))
        .replace(QLatin1String("{D}"), QString::number(day.day()))
        .replace(QLatin1String("{HH}"), pad(hour, 2))
        .replace(QLatin1String("{H}"), QString::number(hour));
    return out;
}

bool validLayout(const QString &layout, QString *why)
{
    static const QStringList tokens = {
        QStringLiteral("YYYY"), QStringLiteral("YY"),    QStringLiteral("MM"),
        QStringLiteral("M"),    QStringLiteral("mon"),   QStringLiteral("Mon"),
        QStringLiteral("MON"),  QStringLiteral("month"), QStringLiteral("Month"),
        QStringLiteral("MONTH"), QStringLiteral("DD"),   QStringLiteral("D"),
        QStringLiteral("HH"),   QStringLiteral("H")};
    const QString l = stripLayout(layout);
    static const QRegularExpression braced(QStringLiteral("\\{([^{}]*)\\}"));
    QString rest = l;
    QRegularExpressionMatchIterator it = braced.globalMatch(l);
    while (it.hasNext()) {
        const QString name = it.next().captured(1);
        if (!tokens.contains(name)) {
            if (why)
                *why = QStringLiteral("{%1}").arg(name);
            return false;
        }
    }
    rest.remove(braced);
    if (rest.contains(QLatin1Char('{')) || rest.contains(QLatin1Char('}'))) {
        if (why)
            *why = QStringLiteral("{ }");
        return false;
    }
    if (l.split(QLatin1Char('/')).contains(QLatin1String(".."))) {
        if (why)
            *why = QStringLiteral("..");
        return false;
    }
    return true;
}

QStringList dayFolders(const QString &cameraFolder, const QDate &day, const QString &layout)
{
    const QString l = stripLayout(layout);
    if (l.isEmpty())
        return {cameraFolder};
    const QDir dir(cameraFolder);
    if (!hasHour(l))
        return {dir.filePath(expandLayout(l, day))};
    QStringList out;
    for (int h = 0; h < 24; ++h)
        out.append(dir.filePath(expandLayout(l, day, h)));
    return out;
}

QString normalizeName(const QString &name)
{
    QString out;
    for (const QChar c : name)
        if (c.isLetterOrNumber())
            out.append(c.toLower());
    return out;
}

QString cameraFolder(const QString &root, const QString &cameraName)
{
    const QString want = normalizeName(cameraName);
    if (root.isEmpty() || want.isEmpty() || !QFileInfo(root).isDir())
        return {};
    const QDir dir(root);
    const QStringList subdirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &sub : subdirs)
        if (normalizeName(sub) == want)
            return dir.filePath(sub);
    for (const QString &sub : subdirs)
        if (newestClipCamera(dir.filePath(sub)) == want)
            return dir.filePath(sub);
    // The root itself chosen as one camera's folder.
    if (newestClipCamera(root) == want)
        return root;
    return {};
}

QString resolveFolder(const QString &folder, const QString &cameraName)
{
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
        return {};
    const QString sub = cameraFolder(folder, cameraName);
    return sub.isEmpty() ? folder : sub;
}

double probeDuration(const QString &path)
{
    const QFileInfo info(path);
    const QString key = path + QLatin1Char('|') + QString::number(info.size()) + QLatin1Char('|')
                        + QString::number(info.lastModified().toMSecsSinceEpoch());
    static QMutex mutex;
    static QHash<QString, double> cache;
    {
        QMutexLocker lock(&mutex);
        const auto it = cache.constFind(key);
        if (it != cache.constEnd())
            return *it;
    }
    double seconds = 0;
    AVFormatContext *fmt = nullptr;
    const QByteArray url = QFile::encodeName(path);
    if (avformat_open_input(&fmt, url.constData(), nullptr, nullptr) == 0) {
        // MP4 carries its length in the header; only read further when it doesn't.
        if (fmt->duration <= 0)
            avformat_find_stream_info(fmt, nullptr);
        if (fmt->duration > 0)
            seconds = double(fmt->duration) / AV_TIME_BASE;
        avformat_close_input(&fmt);
    }
    if (seconds <= 0) {
        qCInfo(lcCore).noquote() << "nas: couldn't read the length of" << path;
        return 0; // not cached: the camera may still be writing it
    }
    QMutexLocker lock(&mutex);
    cache.insert(key, seconds);
    return seconds;
}

QVector<Clip> clipsForDay(const QString &cameraFolder, const QDate &day,
                          const DurationProbe &probe, const QString &layout)
{
    QVector<Clip> out;
    if (cameraFolder.isEmpty() || !day.isValid())
        return out;
    const QDateTime dayStart(day, QTime(0, 0));
    const QDateTime dayEnd(day.addDays(1), QTime(0, 0));
    // The previous day's folder too, for a clip that runs past midnight.
    const QStringList folders = unique(dayFolders(cameraFolder, day.addDays(-1), layout)
                                       + dayFolders(cameraFolder, day, layout));
    for (const QString &folder : folders) {
        const QStringList files = clipFiles(folder);
        if (files.isEmpty())
            continue;
        const QVector<Snapshot> snaps = snapshotsIn(folder);
        for (const QString &f : files) {
            Clip c;
            if (!clipStart(f, &c.start))
                continue;
            // Only clips from an hour before midnight can reach into the day:
            // don't open the others (a month folder holds the whole month).
            if (c.start < dayStart.addSecs(-3600) || c.start >= dayEnd)
                continue;
            c.path = QDir(folder).filePath(f);
            c.duration = probe ? probe(c.path) : 0;
            if (c.duration <= 0)
                c.duration = kFallbackDuration;
            if (c.end() > dayStart) {
                c.snapshot = snapshotFor(c, snaps);
                out.append(c);
            }
        }
    }
    std::sort(out.begin(), out.end(),
              [](const Clip &a, const Clip &b) { return a.start < b.start; });
    return out;
}

namespace {
// Clips in these folders that start on [from, to), oldest first, with
// snapshots but without lengths.
QVector<Clip> clipsBetween(const QStringList &folders, const QDate &from, const QDate &to)
{
    QVector<Clip> out;
    for (const QString &folder : folders) {
        const QStringList files = clipFiles(folder);
        if (files.isEmpty())
            continue;
        const QVector<Snapshot> snaps = snapshotsIn(folder);
        for (const QString &f : files) {
            Clip c;
            if (!clipStart(f, &c.start) || c.start.date() < from || c.start.date() >= to)
                continue;
            c.path = QDir(folder).filePath(f);
            c.snapshot = snapshotFor(c, snaps);
            out.append(c);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const Clip &a, const Clip &b) { return a.start < b.start; });
    return out;
}

QStringList monthFolders(const QString &cameraFolder, const QDate &first, const QString &layout)
{
    QStringList folders;
    for (int d = 0; d < first.daysInMonth(); ++d)
        folders += dayFolders(cameraFolder, first.addDays(d), layout);
    return unique(folders);
}
} // namespace

QVector<Clip> clipsOn(const QString &cameraFolder, const QDate &day, const QString &layout)
{
    if (cameraFolder.isEmpty() || !day.isValid())
        return {};
    return clipsBetween(dayFolders(cameraFolder, day, layout), day, day.addDays(1));
}

QVector<Clip> clipsInMonth(const QString &cameraFolder, int year, int month,
                           const QString &layout)
{
    const QDate first(year, month, 1);
    if (cameraFolder.isEmpty() || !first.isValid())
        return {};
    return clipsBetween(monthFolders(cameraFolder, first, layout), first, first.addMonths(1));
}

QList<int> daysWithClips(const QString &cameraFolder, int year, int month, const QString &layout)
{
    QList<int> out;
    const QDate first(year, month, 1);
    if (cameraFolder.isEmpty() || !first.isValid())
        return out;
    QSet<int> days;
    for (const QString &folder : monthFolders(cameraFolder, first, layout)) {
        for (const QString &f : clipFiles(folder)) {
            QDateTime t;
            if (clipStart(f, &t) && t.date().year() == year && t.date().month() == month)
                days.insert(t.date().day());
        }
    }
    out = days.values();
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace rl::nas
