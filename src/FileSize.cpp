#include "FileSize.h"

#include <QPainter>
#include <array>
#include <cmath>

namespace {

double luminance(const QColor &color)
{
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

std::array<QColor, 4> byteColors(const QColor &background)
{
    const double base = luminance(background);
    const bool dark = base < 0.179;
    std::array<QColor, 4> colors = dark
        ? std::array<QColor, 4>{QColor("#b3b3b3"), QColor("#cccccc"), QColor("#ff8080"), QColor("#e8b954")}
        : std::array<QColor, 4>{QColor("#5c5c5c"), QColor("#707070"), QColor("#cc4343"), QColor("#b58d38")};
    // Blend toward white or black only as far as needed for small text.
    for (auto &color : colors) {
        const QColor original = color;
        for (int step = 1; step <= 20; ++step) {
            const double ink = luminance(color);
            if ((qMax(ink, base) + 0.05) >= 4.5 * (qMin(ink, base) + 0.05))
                break;
            const auto blend = [=](int c) { return (c * (20 - step) + (dark ? 255 : 0) * step) / 20; };
            color.setRgb(blend(original.red()), blend(original.green()), blend(original.blue()));
        }
    }
    return colors;
}

} // namespace

QList<QTextLayout::FormatRange> byteFormats(QStringView text, const QColor &background)
{
    // Adjacent rows usually share a palette. Avoid repeating the contrast calculation.
    static thread_local QColor lastBackground;
    static thread_local std::array<QColor, 4> colors;
    if (lastBackground != background) {
        colors = byteColors(background);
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
