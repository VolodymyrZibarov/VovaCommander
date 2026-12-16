#pragma once

#include <QString>

inline QString formatByteCount(qint64 bytes)
{
    QString text = QString::number(bytes);
    const qsizetype firstDigit = bytes < 0 ? 1 : 0;
    for (qsizetype position = text.size() - 3; position > firstDigit; position -= 3)
        text.insert(position, u' ');
    return text;
}
