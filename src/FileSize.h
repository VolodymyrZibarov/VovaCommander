#pragma once

#include <QLabel>
#include <QString>
#include <QTextLayout>

inline QString formatByteCount(qint64 bytes)
{
    QString text = QString::number(bytes);
    const qsizetype firstDigit = bytes < 0 ? 1 : 0;
    for (qsizetype position = text.size() - 3; position > firstDigit; position -= 3)
        text.insert(position, u' ');
    return text;
}

// Each space-grouped number gets its own units, including link and target sizes.
QList<QTextLayout::FormatRange> byteFormats(QStringView text, const QColor &background);

class ByteCountLabel final : public QLabel
{
public:
    using QLabel::QLabel;
    void setCounts(const QString &prefix, const QString &counts, const QString &suffix = {});

protected:
    void paintEvent(QPaintEvent *) override;

private:
    int start_ = 0;
    int length_ = 0;
};
