#include "Util.h"

#include <QLocale>
#include <QUrl>

QString Util::bytes(double n)
{
    static const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int u = 0;
    while (n >= 1024 && u < 5) {
        n /= 1024;
        ++u;
    }
    return QStringLiteral("%1 %2").arg(QString::number(n, 'f', u == 0 || n >= 100 ? 0 : 1), QLatin1String(units[u]));
}

QDateTime Util::parseTime(const QString &iso)
{
    if (iso.isEmpty() || iso.startsWith("0001-") || iso.startsWith("1970-01-01T00:00:00"))
        return {};
    return QDateTime::fromString(iso, Qt::ISODateWithMs);
}

QString Util::date(const QString &iso)
{
    const QDateTime t = parseTime(iso);
    return t.isValid() ? QLocale().toString(t.toLocalTime(), QLocale::ShortFormat) : QString();
}

QString Util::age(const QString &iso)
{
    const QDateTime t = parseTime(iso);
    if (!t.isValid())
        return QStringLiteral("never");
    qint64 s = t.secsTo(QDateTime::currentDateTimeUtc());
    const bool future = s < 0;
    s = qAbs(s);
    QString text;
    if (s < 60)
        text = QStringLiteral("%1 s").arg(s);
    else if (s < 3600)
        text = QStringLiteral("%1 min").arg(s / 60);
    else if (s < 86400)
        text = QStringLiteral("%1 h").arg(s / 3600);
    else if (s < 86400 * 60)
        text = QStringLiteral("%1 d").arg(s / 86400);
    else if (s < 86400 * 730)
        text = QStringLiteral("%1 mo").arg(s / (86400 * 30));
    else
        text = QStringLiteral("%1 y").arg(s / (86400 * 365));
    return future ? QStringLiteral("in %1").arg(text) : QStringLiteral("%1 ago").arg(text);
}

QString Util::enc(const QString &s)
{
    return QString::fromUtf8(QUrl::toPercentEncoding(s));
}

QString Util::lastSegment(const QString &url)
{
    QString s = url.section('?', 0, 0);
    return QUrl::fromPercentEncoding(s.section('/', -1).toUtf8());
}
