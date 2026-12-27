#pragma once

#include <QPainter>
#include <array>
#include <memory>
#include <vector>

// Accumulate subpixel files in device pixels. Only allocate blocks where
// tiny files occur. Blending once per pixel makes the result order independent.
class SpacePixels
{
    static constexpr int side = 32;
    struct Sample
    {
        float r = 0, g = 0, b = 0, coverage = 0;

        void add(QRgb color, float weight)
        {
            r += qRed(color) * weight;
            g += qGreen(color) * weight;
            b += qBlue(color) * weight;
            coverage += weight;
        }

        QRgb pixel() const
        {
            if (!coverage)
                return 0;
            const int alpha = qMin(255, qRound(255 * coverage));
            const float scale = alpha / (255 * coverage);
            return qRgba(qRound(r * scale), qRound(g * scale), qRound(b * scale), alpha);
        }
    };
    using Block = std::array<Sample, side * side>;
    std::vector<std::unique_ptr<Block>> blocks;
    int columns = 0;
    QSize size;
    double ratio = 1;

public:
    void reset(QSize logicalSize, double deviceRatio)
    {
        ratio = deviceRatio;
        size = logicalSize * ratio;
        columns = (size.width() + side - 1) / side;
        blocks.clear();
        blocks.resize(columns * ((size.height() + side - 1) / side));
    }

    void add(QRectF rect, QRgb color)
    {
        const auto area = QRectF(rect.topLeft() * ratio, rect.size() * ratio)
                              .intersected(QRectF(QPointF(), size));
        if (area.isEmpty())
            return;
        const auto span = area.toAlignedRect().intersected(QRect(QPoint(), size));
        for (int y = span.top(); y <= span.bottom(); ++y) {
            const double dy = qMin(y + 1.0, area.bottom()) - qMax(double(y), area.top());
            for (int x = span.left(); x <= span.right(); ++x) {
                const double dx = qMin(x + 1.0, area.right()) - qMax(double(x), area.left());
                auto &block = blocks[(y / side) * columns + x / side];
                if (!block)
                    block = std::make_unique<Block>();
                (*block)[(y % side) * side + x % side].add(color, float(dx * dy));
            }
        }
    }

    void paint(QPainter &p) const
    {
        QImage image(side, side, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(ratio);
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (!blocks[i])
                continue;
            auto *row = reinterpret_cast<QRgb *>(image.bits());
            for (const auto &sample : *blocks[i])
                *row++ = sample.pixel();
            p.drawImage(QPointF(int(i) % columns * side, int(i) / columns * side) / ratio, image);
        }
    }
};
