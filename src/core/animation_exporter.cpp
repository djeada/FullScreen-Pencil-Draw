/**
 * @file animation_exporter.cpp
 */
#include "animation_exporter.h"
#include "../widgets/partial_painting.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <algorithm>

namespace {

/// A hand sets off and stops softly.
qreal eased(qreal t) {
  const qreal soft = t * t * (3 - 2 * t);
  return 0.4 * t + 0.6 * soft;
}

QStringList codecFor(const QString &ending, bool keepAlpha) {
  if (ending == QLatin1String("gif"))
    return {QStringLiteral("-vf"),
            QStringLiteral("split[a][b];[a]palettegen[p];[b][p]paletteuse")};
  // Say which colours are meant, or players guess.
  QStringList codec{QStringLiteral("-vf"),
                    QStringLiteral("scale=out_color_matrix=bt709"),
                    QStringLiteral("-pix_fmt"),
                    keepAlpha ? QStringLiteral("yuva420p")
                              : QStringLiteral("yuv420p"),
                    QStringLiteral("-colorspace"),
                    QStringLiteral("bt709"),
                    QStringLiteral("-color_primaries"),
                    QStringLiteral("bt709"),
                    QStringLiteral("-color_trc"),
                    QStringLiteral("bt709")};
  if (ending == QLatin1String("webm"))
    return codec << QStringLiteral("-c:v") << QStringLiteral("libvpx-vp9")
                 << QStringLiteral("-crf") << QStringLiteral("24")
                 << QStringLiteral("-b:v") << QStringLiteral("0");
  return codec << QStringLiteral("-c:v") << QStringLiteral("libx264")
               << QStringLiteral("-crf") << QStringLiteral("16")
               << QStringLiteral("-movflags") << QStringLiteral("+faststart");
}

} // namespace

AnimationExporter::AnimationExporter(const DocumentExporter &document,
                                     const QRectF &area, const QSize &size)
    : document_(document), area_(area),
      // Video needs even numbers.
      size_(qMax(2, size.width() / 2 * 2), qMax(2, size.height() / 2 * 2)) {}

void AnimationExporter::setSteps(const QList<AnimationStep> &steps) {
  turns_.clear();
  for (const AnimationStep &step : steps) {
    qreal ink = 0;
    for (const QGraphicsItem *item : step.items)
      ink += inkOf(item);
    qreal now = step.start;
    for (const QGraphicsItem *item : step.items) {
      const qreal share = ink > 0 ? step.seconds * inkOf(item) / ink : 0;
      turns_.insert(item, {now, now + share});
      now += share;
    }
  }
}

qreal AnimationExporter::secondsFor(const QList<QGraphicsItem *> &items) {
  qreal seconds = 0;
  for (const QGraphicsItem *item : items)
    seconds += qBound(0.2, inkOf(item) / 1500, 2.5);
  return seconds;
}

qreal AnimationExporter::progressOf(const QGraphicsItem *item,
                                    qreal time) const {
  const auto turn = turns_.constFind(item);
  if (turn == turns_.constEnd() || time >= turn->end)
    return 1;
  if (time <= turn->start)
    return 0;
  return eased((time - turn->start) / (turn->end - turn->start));
}

bool AnimationExporter::changesBetween(qreal from, qreal to) const {
  return std::any_of(turns_.begin(), turns_.end(), [&](const Turn &turn) {
    return turn.start <= to && turn.end >= from;
  });
}

QImage AnimationExporter::frameAt(qreal time, bool keepAlpha) const {
  DocumentExporter now = document_;
  now.setProgress([this, time](const QGraphicsItem *item) {
    return progressOf(item, time);
  });
  const QImage picture =
      now.renderImage(area_, size_, QImage::Format_ARGB32_Premultiplied);
  if (keepAlpha)
    return picture.convertToFormat(QImage::Format_ARGB32);
  // Most video knows no transparency.
  QImage opaque(size_, QImage::Format_RGB32);
  opaque.fill(Qt::white);
  QPainter(&opaque).drawImage(0, 0, picture);
  return opaque;
}

QString AnimationExporter::encoder() {
  return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
}

bool AnimationExporter::canWrite(const QString &fileName) {
  static const QStringList endings{
      QStringLiteral("mp4"), QStringLiteral("webm"), QStringLiteral("gif")};
  return endings.contains(QFileInfo(fileName).suffix().toLower());
}

ExportResult AnimationExporter::write(const QString &fileName,
                                      int framesPerSecond,
                                      qreal seconds) const {
  ExportResult result;
  const QFileInfo file(fileName);
  const QString ending = file.suffix().toLower();
  const bool seeThrough = document_.background().alpha() < 255;
  const bool keepAlpha = seeThrough && ending == QLatin1String("webm");
  // Written beside its place first: a failed export leaves an old file alone.
  const QString unfinished =
      file.dir().filePath(QStringLiteral(".%1.unfinished.%2")
                              .arg(file.completeBaseName(), file.suffix()));
  QProcess program;
  program.setStandardOutputFile(QProcess::nullDevice());
  program.start(
      encoder(),
      QStringList{
          QStringLiteral("-loglevel"), QStringLiteral("error"),
          QStringLiteral("-y"), QStringLiteral("-f"),
          QStringLiteral("rawvideo"), QStringLiteral("-pix_fmt"),
          keepAlpha ? QStringLiteral("bgra") : QStringLiteral("bgr0"),
          QStringLiteral("-s"),
          QStringLiteral("%1x%2").arg(size_.width()).arg(size_.height()),
          QStringLiteral("-r"), QString::number(framesPerSecond),
          QStringLiteral("-i"), QStringLiteral("-")}
          << codecFor(ending, keepAlpha) << unfinished);
  if (!program.waitForStarted()) {
    result.error = QStringLiteral("ffmpeg could not be started: %1")
                       .arg(program.errorString());
    return result;
  }
  const int frames = qMax(1, qRound(seconds * framesPerSecond));
  QImage frame;
  qreal before = -1;
  for (int i = 0; i < frames; ++i) {
    const qreal now = qreal(i) / framesPerSecond;
    if (frame.isNull() || changesBetween(before, now))
      frame = frameAt(now, keepAlpha);
    before = now;
    for (int y = 0; y < frame.height(); ++y)
      program.write(reinterpret_cast<const char *>(frame.constScanLine(y)),
                    qint64(frame.width()) * 4);
    while (program.bytesToWrite() > 0 && program.waitForBytesWritten(-1)) {
    }
    if (program.state() != QProcess::Running)
      break;
  }
  program.closeWriteChannel();
  program.waitForFinished(-1);
  if (program.exitStatus() != QProcess::NormalExit || program.exitCode() != 0) {
    QFile::remove(unfinished);
    result.error =
        QStringLiteral("ffmpeg failed: %1")
            .arg(QString::fromLocal8Bit(program.readAllStandardError())
                     .trimmed()
                     .left(500));
    return result;
  }
  QFile::remove(fileName);
  if (!QFile::rename(unfinished, fileName)) {
    QFile::remove(unfinished);
    result.error = QStringLiteral("Could not write %1.").arg(fileName);
    return result;
  }
  if (seeThrough && !keepAlpha)
    result.warnings << QStringLiteral(
        "The page of this video is white: only a .webm stays transparent.");
  result.ok = true;
  return result;
}
