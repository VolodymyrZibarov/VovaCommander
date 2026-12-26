#include "FileSize.h"

#include "TextColors.h"

#include <QPainter>

QList<QTextLayout::FormatRange> byteFormats(QStringView text, const QColor &background)
{
    // Adjacent rows usually share a palette. Avoid repeating the contrast calculation.
    static thread_local QColor lastBackground;
    static thread_local std::array<QColor, 4> colors;
    if (lastBackground != background) {
        colors = TextColors::forBackground<4>(background,
            {QColor("#5c5c5c"), QColor("#707070"), QColor("#a35757"), QColor("#917339")},
            {QColor("#b3b3b3"), QColor("#cccccc"), QColor("#dfa1a1"), QColor("#dbbd80")});
        lastBackground = background;
    }
    QList<QTextLayout::FormatRange> ranges;
    int group = 0;
    for (int end = int(text.size()); end > 0;) {
        if (!text[end - 1].isDigit()) {
            if (text[end - 1] != u' ')
                group = 0;
            --end;
            continue;
        }
        int start = end - 1;
        while (start > 0 && text[start - 1].isDigit())
            --start;
        QTextCharFormat format;
        format.setForeground(colors[qMin(group, 3)]);
        ++group;
        ranges.prepend({start, end - start, format});
        end = start;
    }
    return ranges;
}

void ByteCountLabel::setCounts(const QString &prefix, const QString &counts, const QString &suffix)
{
    start_ = int(prefix.size());
    length_ = int(counts.size());
    setText(prefix + counts + suffix);
}

void ByteCountLabel::paintEvent(QPaintEvent *)
{
    const QString value = text();
    const auto area = contentsRect();
    auto formats = byteFormats(QStringView(value).mid(start_, length_), palette().color(backgroundRole()));
    for (auto &range : formats)
        range.start += start_;

    QTextLayout layout(value, font(), this);
    QTextOption option(alignment() & Qt::AlignHorizontal_Mask);
    option.setWrapMode(wordWrap() ? QTextOption::WordWrap : QTextOption::NoWrap);
    layout.setTextOption(option);
    layout.setFormats(formats);
    layout.beginLayout();
    qreal height = 0;
    while (true) {
        auto line = layout.createLine();
        if (!line.isValid())
            break;
        line.setLineWidth(area.width());
        line.setPosition({0, height});
        height += line.height();
    }
    layout.endLayout();
    QPainter painter(this);
    painter.setPen(palette().color(foregroundRole()));
    layout.draw(&painter, QPointF(area.left(), area.top() + (area.height() - height) / 2));
}
