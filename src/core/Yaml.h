// YAML <-> QJson conversion, used for the "edit as YAML" views that mirror
// `incus config edit`, `incus profile edit` and friends.
#pragma once

#include <QJsonValue>
#include <QString>

namespace Yaml {
QString dump(const QJsonValue &value);
QJsonValue parse(const QString &text, QString *error = nullptr);
}
