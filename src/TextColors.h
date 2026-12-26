#pragma once

#include <QColor>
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

} // namespace TextColors
