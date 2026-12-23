/**
 * @file json_schema.h
 * @brief Checks tool arguments against the schema shown to the assistant.
 */
#ifndef JSON_SCHEMA_H
#define JSON_SCHEMA_H

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace JsonSchema {

/**
 * What is wrong with @p value, naming the place ("objects[2].fill"), or an
 * empty string. Covers the keywords the tool list uses: type, enum, required,
 * properties, additionalProperties: false, items, minItems, maxItems, minimum,
 * maximum, maxLength.
 */
QString problem(const QJsonValue &value, const QJsonObject &schema,
                const QString &where = QString());

} // namespace JsonSchema

#endif // JSON_SCHEMA_H
