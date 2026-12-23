/**
 * @file json_schema.cpp
 */
#include "json_schema.h"
#include <QJsonArray>
#include <QStringList>
#include <cmath>

namespace JsonSchema {
namespace {

QString typeOf(const QJsonValue &value) {
  switch (value.type()) {
  case QJsonValue::Bool:
    return QStringLiteral("boolean");
  case QJsonValue::Double:
    return QStringLiteral("number");
  case QJsonValue::String:
    return QStringLiteral("string");
  case QJsonValue::Array:
    return QStringLiteral("array");
  case QJsonValue::Object:
    return QStringLiteral("object");
  default:
    return QStringLiteral("null");
  }
}

QString name(const QString &where) {
  return where.isEmpty() ? QStringLiteral("The arguments")
                         : QStringLiteral("\"%1\"").arg(where);
}

QString join(const QString &where, const QString &key) {
  return where.isEmpty() ? key : where + QLatin1Char('.') + key;
}

} // namespace

QString problem(const QJsonValue &value, const QJsonObject &schema,
                const QString &where) {
  const QString type = schema["type"].toString();
  const QString actual = typeOf(value);
  if (type == QLatin1String("integer")) {
    if (!value.isDouble() || value.toDouble() != std::floor(value.toDouble()))
      return QStringLiteral("%1 must be a whole number.").arg(name(where));
  } else if (!type.isEmpty() && type != actual) {
    return QStringLiteral("%1 must be of type %2, not %3.")
        .arg(name(where), type, actual);
  }

  if (schema.contains("enum") && !schema["enum"].toArray().contains(value)) {
    QStringList allowed;
    for (const QJsonValue &one : schema["enum"].toArray())
      allowed.append(one.toVariant().toString());
    return QStringLiteral("%1 must be one of: %2.")
        .arg(name(where), allowed.join(QStringLiteral(", ")));
  }

  if (value.isDouble()) {
    const double number = value.toDouble();
    if (schema.contains("minimum") && number < schema["minimum"].toDouble())
      return QStringLiteral("%1 must be at least %2.")
          .arg(name(where))
          .arg(schema["minimum"].toDouble());
    if (schema.contains("maximum") && number > schema["maximum"].toDouble())
      return QStringLiteral("%1 must be at most %2.")
          .arg(name(where))
          .arg(schema["maximum"].toDouble());
  } else if (value.isString()) {
    if (schema.contains("maxLength") &&
        value.toString().size() > schema["maxLength"].toInt())
      return QStringLiteral("%1 is longer than %2 characters.")
          .arg(name(where))
          .arg(schema["maxLength"].toInt());
  } else if (value.isArray()) {
    const QJsonArray array = value.toArray();
    if (array.size() < schema["minItems"].toInt(0))
      return QStringLiteral("%1 needs at least %2 entries.")
          .arg(name(where))
          .arg(schema["minItems"].toInt());
    if (schema.contains("maxItems") &&
        array.size() > schema["maxItems"].toInt())
      return QStringLiteral("%1 may have at most %2 entries.")
          .arg(name(where))
          .arg(schema["maxItems"].toInt());
    if (schema.contains("items")) {
      const QJsonObject items = schema["items"].toObject();
      for (int i = 0; i < array.size(); ++i) {
        const QString wrong = problem(
            array.at(i), items, QStringLiteral("%1[%2]").arg(where).arg(i));
        if (!wrong.isEmpty())
          return wrong;
      }
    }
  } else if (value.isObject()) {
    const QJsonObject object = value.toObject();
    const QJsonObject properties = schema["properties"].toObject();
    for (const QJsonValue &key : schema["required"].toArray())
      if (!object.contains(key.toString()))
        return QStringLiteral("%1 is missing.")
            .arg(name(join(where, key.toString())));
    for (auto it = object.begin(); it != object.end(); ++it) {
      if (!properties.contains(it.key())) {
        if (schema["additionalProperties"].isBool() &&
            !schema["additionalProperties"].toBool())
          return QStringLiteral("%1 is not known here. Known: %2.")
              .arg(name(join(where, it.key())),
                   properties.keys().join(QStringLiteral(", ")));
        continue;
      }
      const QString wrong = problem(it.value(), properties[it.key()].toObject(),
                                    join(where, it.key()));
      if (!wrong.isEmpty())
        return wrong;
    }
  }
  return {};
}

} // namespace JsonSchema
