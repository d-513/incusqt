#include "Yaml.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <yaml-cpp/yaml.h>

namespace {

// A plain scalar that YAML would read back as something other than a string
// has to be quoted (Incus config values such as "true" or "4" are strings).
bool needsQuotes(const QString &s)
{
    static const QRegularExpression special(
        QStringLiteral("^(|~|null|true|false|yes|no|on|off|[-+]?(\\d[\\d_]*)?\\.?\\d*([eE][-+]?\\d+)?|0x[0-9a-fA-F]+|"
                       "\\.inf|\\.nan|[-+]\\.inf)$"),
        QRegularExpression::CaseInsensitiveOption);
    return special.match(s).hasMatch();
}

void emitValue(YAML::Emitter &out, const QJsonValue &v)
{
    switch (v.type()) {
    case QJsonValue::Object: {
        const QJsonObject o = v.toObject();
        out << YAML::BeginMap;
        for (auto it = o.begin(); it != o.end(); ++it) {
            out << YAML::Key << it.key().toStdString() << YAML::Value;
            emitValue(out, it.value());
        }
        out << YAML::EndMap;
        break;
    }
    case QJsonValue::Array: {
        const QJsonArray a = v.toArray();
        if (a.isEmpty())
            out << YAML::Flow;
        out << YAML::BeginSeq;
        for (const QJsonValue &e : a)
            emitValue(out, e);
        out << YAML::EndSeq;
        break;
    }
    case QJsonValue::String: {
        const QString s = v.toString();
        if (s.contains('\n'))
            out << YAML::Literal << s.toStdString();
        else if (needsQuotes(s))
            out << YAML::DoubleQuoted << s.toStdString();
        else
            out << s.toStdString();
        break;
    }
    case QJsonValue::Bool:
        out << v.toBool();
        break;
    case QJsonValue::Double: {
        const double d = v.toDouble();
        if (d == double(qint64(d)))
            out << qint64(d);
        else
            out << d;
        break;
    }
    default:
        out << YAML::Null;
    }
}

QJsonValue convert(const YAML::Node &n)
{
    switch (n.Type()) {
    case YAML::NodeType::Map: {
        QJsonObject o;
        for (const auto &kv : n)
            o.insert(QString::fromStdString(kv.first.as<std::string>()), convert(kv.second));
        return o;
    }
    case YAML::NodeType::Sequence: {
        QJsonArray a;
        for (const auto &e : n)
            a.append(convert(e));
        return a;
    }
    case YAML::NodeType::Scalar: {
        const QString s = QString::fromStdString(n.Scalar());
        if (n.Tag() == "!") // quoted or block scalar: always a string
            return s;
        const QString l = s.toLower();
        if (l == "true")
            return true;
        if (l == "false")
            return false;
        if (l == "null" || l == "~" || s.isEmpty())
            return QJsonValue::Null;
        bool ok = false;
        const qlonglong i = s.toLongLong(&ok);
        if (ok)
            return i;
        const double d = s.toDouble(&ok);
        if (ok)
            return d;
        return s;
    }
    default:
        return QJsonValue::Null;
    }
}

} // namespace

QString Yaml::dump(const QJsonValue &value)
{
    YAML::Emitter out;
    out.SetIndent(2);
    emitValue(out, value);
    return QString::fromUtf8(out.c_str()) + '\n';
}

QJsonValue Yaml::parse(const QString &text, QString *error)
{
    try {
        return convert(YAML::Load(text.toStdString()));
    } catch (const YAML::Exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return QJsonValue::Undefined;
    }
}
