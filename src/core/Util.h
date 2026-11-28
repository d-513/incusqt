#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>

namespace Util {
QString bytes(double n);                 // 1536 -> "1.5 KiB"
QString age(const QString &iso);         // "3 days ago"
QString date(const QString &iso);        // local date and time, "" for the zero time
QDateTime parseTime(const QString &iso);
QString enc(const QString &pathSegment); // percent-encode one URL path segment
QString lastSegment(const QString &url); // "/1.0/profiles/default?project=x" -> "default"
}
