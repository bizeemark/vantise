#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QVector>

#include <functional>

namespace rl::nas {

// Clips a camera saved to remote storage (a NAS share, an FTP target, any
// folder), read straight from a folder on this computer (a share is mounted by
// the OS — the app speaks no NFS/SMB). Reolink cameras write them as
//
//   <root>/<camera folder>/<YYYY>/<MM>/<DD>/<Name>_<NN>_<YYYYMMDDHHMMSS>.mp4
//
// where the time is the clip's start in local time, and a JPEG snapshot sits
// beside each clip under its own (slightly later) timestamp.
//
// The folders under the camera folder follow a layout: a pattern of tokens
// (see expandLayout), "{YYYY}/{MM}/{DD}" for Reolink. A clip's start comes
// from its file name: Reolink's form, else the first date-and-time in it
// (20261213153000, 20261213_153000, 2026-12-13_15-30-00, …).

// Reolink's layout.
inline constexpr const char *kReolinkLayout = "{YYYY}/{MM}/{DD}";

// The folder path for a day (and an hour, for layouts with {HH}/{H}):
//   {YYYY} 2026   {YY} 26
//   {MM} 01-12    {M} 1-12    {mon} dec  {Mon} Dec  {MON} DEC
//   {month} december  {Month} December  {MONTH} DECEMBER
//   {DD} 01-31    {D} 1-31    {HH} 00-23  {H} 0-23
// Month names are English, as cameras write them. An empty layout means the
// clips sit straight in the camera folder.
QString expandLayout(const QString &layout, const QDate &day, int hour = 0);
// Whether a layout uses only the tokens above (why not, if not).
bool validLayout(const QString &layout, QString *why = nullptr);
// The folders a day's clips are in under a camera folder: one, or 24 for a
// layout with an hour folder. A layout that stops above the day (a month
// folder) gives the folder the whole month shares.
QStringList dayFolders(const QString &cameraFolder, const QDate &day,
                       const QString &layout = QLatin1String(kReolinkLayout));

struct Clip {
    QString path;
    QDateTime start;      // local time, from the file name
    double duration = 0;  // seconds, from the file itself
    QString snapshot;     // the JPEG the camera saved with it; empty if none
    QDateTime end() const { return start.addMSecs(qint64(duration * 1000)); }
};

// Parses "<Name>_<NN>_<YYYYMMDDHHMMSS>.mp4" (the name may contain underscores).
// Fills any of the out-parameters given; false if the name isn't of that form.
bool parseClipName(const QString &fileName, QString *camera = nullptr, int *channel = nullptr,
                   QDateTime *start = nullptr);

// A clip's start from its file name (any .mp4): Reolink's form, else the
// first date and time in it.
bool clipStart(const QString &fileName, QDateTime *start);

// Lower-case letters and digits only, so "Front Door", "front_door" and
// "FrontDoor" all compare equal.
QString normalizeName(const QString &name);

// The folder holding this camera's clips under root: a subfolder named like
// the camera, else one whose clips carry the camera's name, else root itself
// when root is already a camera folder with that camera's clips. Empty if
// none matches.
QString cameraFolder(const QString &root, const QString &cameraName);
// A camera's remote storage folder as set: the subfolder cameraFolder finds
// when the folder holds several cameras' folders, else the folder itself.
// Empty when it isn't a folder.
QString resolveFolder(const QString &folder, const QString &cameraName);

// Reads a clip's length in seconds; 0 when it can't be read.
using DurationProbe = std::function<double(const QString &path)>;
// FFmpeg-backed probe, remembered per file (path, size, modification time) so
// a day's folder is only read once.
double probeDuration(const QString &path);

// Every clip that overlaps the given local day, sorted by start: the day's own
// folder plus the previous day's, for a clip that runs past midnight. A clip
// whose length can't be read is given kFallbackDuration so it still shows.
inline constexpr double kFallbackDuration = 30;
QVector<Clip> clipsForDay(const QString &cameraFolder, const QDate &day,
                          const DurationProbe &probe = probeDuration,
                          const QString &layout = QLatin1String(kReolinkLayout));

// One day folder's clips, oldest first, with snapshots but without lengths.
QVector<Clip> clipsOn(const QString &cameraFolder, const QDate &day,
                      const QString &layout = QLatin1String(kReolinkLayout));

// Every clip in a month, oldest first, with snapshots but without lengths
// (duration 0): for the thumbnail view, which shouldn't have to open each file.
QVector<Clip> clipsInMonth(const QString &cameraFolder, int year, int month,
                           const QString &layout = QLatin1String(kReolinkLayout));

// Days of the month that have at least one clip (for the calendar).
QList<int> daysWithClips(const QString &cameraFolder, int year, int month,
                         const QString &layout = QLatin1String(kReolinkLayout));

} // namespace rl::nas
