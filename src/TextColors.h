#pragma once

#include <QColor>
#include <QDateTime>
#include <array>
#include <cmath>

namespace TextColors {

inline double luminance(const QColor &color)
{
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

template <std::size_t N>
std::array<QColor, N> forBackground(const QColor &background,
                                   const std::array<QColor, N> &lightColors,
                                   const std::array<QColor, N> &darkColors)
{
    const double base = luminance(background);
    const bool dark = base < 0.179;
    auto colors = dark ? darkColors : lightColors;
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

inline const std::array<QColor, 9> &modifiedPalette(const QColor &background)
{
    static thread_local QColor lastBackground;
    static thread_local std::array<QColor, 9> colors;
    if (background != lastBackground) {
        colors = forBackground<9>(background,
            {QColor("#00734f"), QColor("#368000"), QColor("#677600"),
             QColor("#926e00"), QColor("#796d3c"), QColor("#746f60"),
             QColor("#707070"), QColor("#825f63"), QColor("#bc2638")},
            {QColor("#4be6a1"), QColor("#99da51"), QColor("#d4d957"),
             QColor("#ffcf50"), QColor("#e1d39a"), QColor("#d3d0be"),
             QColor("#c0c0c0"), QColor("#cfb3b6"), QColor("#ff777f")});
        lastBackground = background;
    }

    return colors;
}

inline quint8 modifiedBand(const QDateTime &modified, const QDateTime &now, QDateTime *next = nullptr)
{
    const QDateTime boundaries[] = {
        modified.addSecs(60), modified.addSecs(600), modified.addSecs(3600),
        modified.addSecs(86400), modified.addSecs(7 * 86400),
        modified.addMonths(1), modified.addYears(1), modified.addYears(10)
    };
    for (quint8 i = 0; i < std::size(boundaries); ++i) {
        if (now < boundaries[i]) {
            if (next)
                *next = boundaries[i];
            return i;
        }
    }
    return std::size(boundaries);
}

} // namespace TextColors
