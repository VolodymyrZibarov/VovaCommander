#include "SpaceAnalyzer.h"
#include "SpaceTree.h"
#include "SpacePixels.h"
#include "FileSize.h"
#include "UserSettings.h"
#include "TextColors.h"

#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QTimer>
#include <QFile>
#include <QFutureWatcher>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QTextBoundaryFinder>
#include <QToolBar>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {

QString sizeText(qint64 bytes)
{
    return bytes == 1 ? QStringLiteral("1 byte") : QLocale::c().formattedDataSize(bytes, 2);
}

QString compactSize(qint64 bytes)
{
    if (bytes < 1024)
        return QString::number(bytes) + QStringLiteral(" B");
    auto text = QLocale::c().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
    return text.replace(QStringLiteral(".0 "), QStringLiteral(" "));
}

QString exact(qint64 bytes)
{
    if (bytes < 1024)
        return sizeText(bytes);
    return QStringLiteral("%1  (%2 bytes)").arg(sizeText(bytes), formatByteCount(bytes));
}

// Bisect along the longer side. Each child keeps its original weight after removal.
QRectF takePart(QRectF &remaining, double fraction)
{
    QRectF part = remaining;
    if (part.width() >= part.height()) {
        part.setWidth(part.width() * fraction);
        remaining.setLeft(part.right());
    } else {
        part.setHeight(part.height() * fraction);
        remaining.setTop(part.bottom());
    }
    return part;
}

struct Block
{
    QRect rect;
    SpaceNode *node;
};

constexpr int flatSize = 4;
const QColor removedColor("#b54050");
const QColor freeColor("#53606e");
const QColor unknownColor("#886e52");

void fill(QPainter &p, const QRect &rect, QColor base, QRectF area = {}, quint32 shade = 0)
{
    if (area.isEmpty())
        area = rect;
    const auto detail = qBound(0.0, (qMin(area.width(), area.height()) - flatSize) / 9, 1.0);
    if (!detail) {
        p.fillRect(rect, base);
        return;
    }
    QLinearGradient gradient(area.topLeft(), area.bottomRight());
    // Vary the lighting per file while preserving the date column's base color.
    gradient.setColorAt(0, base.darker(100 + qRound(detail * (30 + (shade & 63)))));
    gradient.setColorAt(0.2 + ((shade >> 6) & 65535) / 200000.0, base.lighter(100 + qRound(detail * (8 + (shade >> 22) % 18))));
    gradient.setColorAt(0.58, base);
    gradient.setColorAt(1, base.darker(100 + qRound(detail * (50 + (shade >> 26)))));
    p.fillRect(rect, gradient);
    p.setPen(QColor(0, 0, 0, qRound(85 * detail)));
    p.drawRect(rect.adjusted(0, 0, -1, -1));
}

void caption(QPainter &p, const QRect &rect, const QString &name, qint64 bytes)
{
    const auto metrics = p.fontMetrics();
    const int line = metrics.height();
    if (rect.width() < 56 || rect.height() < line + 10)
        return;
    const auto size = sizeText(bytes);
    const bool both = rect.height() >= 2 * line + 10 && metrics.horizontalAdvance(size) + 14 < rect.width();
    const auto title = metrics.elidedText(name, Qt::ElideMiddle, rect.width() - 14);
    const int width = qMax(metrics.horizontalAdvance(title), both ? metrics.horizontalAdvance(size) : 0);
    QRect label(rect.x() + 3, rect.y() + 3, width + 8, (both ? 2 : 1) * line + 4);
    p.fillRect(label, QColor(8, 17, 30, 180));
    p.setPen(Qt::white);
    p.drawText(label.adjusted(4, 2, -4, -2), Qt::AlignLeft | Qt::AlignTop,
               both ? title + u'\n' + size : title);
}

} // namespace

class SpaceMap final : public QWidget
{
public:
    explicit SpaceMap(SpaceAnalyzer *owner) : QWidget(owner), dialog(owner)
    {
        setObjectName("spaceMap");
        setEnabled(false);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumSize(400, 190);
    }

    std::shared_ptr<SpaceTree> tree;
    std::function<void()> changed;
    QSet<SpaceNode *> marks;
    QSet<SpaceNode *> preview;
    SpaceNode *current = nullptr;

    void setShowLabels(bool show)
    {
        showLabels = show;
        background = {};
        update();
    }

    void start()
    {
        setEnabled(true);
        fit();
    }

    void fit()
    {
        zoom = 1;
        offset = {};
        rebuild();
        setFocus();
    }

    void removed(const QSet<QString> &paths)
    {
        const QDir base(tree->root.name);
        for (const auto &path : paths) {
            auto *node = &tree->root;
            for (const auto &part : base.relativeFilePath(path).split(u'/')) {
                if (!lookup.contains(node)) {
                    auto &index = lookup[node];
                    for (const auto &child : node->children)
                        index.insert(child->name, child.get());
                }
                node = lookup[node].value(part);
                if (!node)
                    break;
            }
            if (node)
                node->markRemoved();
        }
        marks.removeIf([](SpaceNode *node) { return node->gone(); });
        rebuild();
    }

private:
    SpaceAnalyzer *dialog;
    QHash<SpaceNode *, QHash<QString, SpaceNode *>> lookup;

    QList<Block> tiles;
    SpacePixels smallFiles;
    std::array<QColor, 9> colors;
    QHash<SpaceNode *, QRectF> bounds;
    QList<Block> folderBlocks;
    QRect freeRect, unknownRect;
    QRectF filesArea;
    QPixmap background;
    bool showLabels = true;
    double zoom = 1;
    QPointF offset;
    QPoint press;
    QPointF pressOffset;
    Qt::MouseButton panButton = Qt::NoButton;
    bool dragging = false;

    // Split only in the original, fitted coordinates. Project afterwards, so
    // neither pixel rounding nor the viewport changes a split during zoom.
    QRectF project(const QRectF &area) const
    {
        return {area.topLeft() * zoom - offset, area.size() * zoom};
    }

    QRect visible(const QRectF &area) const
    {
        // Round shared edges, never a tile's width independently of its origin.
        const auto clipped = area.intersected(QRectF(rect()));
        const int x = qRound(clipped.left());
        const int y = qRound(clipped.top());
        return {x, y, qRound(clipped.right()) - x, qRound(clipped.bottom()) - y};
    }

    using Iterator = std::vector<std::unique_ptr<SpaceNode>>::const_iterator;

    static Iterator splitRange(Iterator first, Iterator end, qint64 offsetBytes)
    {
        const auto total = (*(end - 1))->cumulative - offsetBytes;
        const auto middle = offsetBytes + total / 2;
        auto mid = std::lower_bound(first, end - 1, middle,
            [](const auto &node, qint64 value) { return node->cumulative < value; });
        if (mid == first || (*mid)->cumulative - middle < middle - (*(mid - 1))->cumulative)
            ++mid;
        if (mid == end)
            --mid;
        return mid;
    }

    // Locate even a completely off-screen mark without laying out unrelated files.
    QRectF worldRect(const SpaceNode *node) const
    {
        if (!node->parent)
            return filesArea;
        auto area = worldRect(node->parent);
        auto first = node->parent->children.cbegin();
        auto end = node->parent->children.cend();
        qint64 start = 0;
        while (end - first > 1) {
            const auto mid = splitRange(first, end, start);
            const auto split = (*(mid - 1))->cumulative;
            const auto total = (*(end - 1))->cumulative - start;
            const auto left = takePart(area, double(split - start) / total);
            if (node->cumulative <= split) {
                end = mid;
                area = left;
            } else {
                first = mid;
                start = split;
            }
        }
        return area;
    }

    void layoutRange(Iterator first, Iterator end, qint64 offsetBytes, QRectF area)
    {
        const auto screen = project(area);
        if (first == end || !screen.intersects(QRectF(rect())))
            return;
        if (end - first > 1) {
            const auto mid = splitRange(first, end, offsetBytes);
            const auto total = (*(end - 1))->cumulative - offsetBytes;
            const auto split = (*(mid - 1))->cumulative;
            const auto left = takePart(area, double(split - offsetBytes) / total);
            layoutRange(first, mid, offsetBytes, left);
            layoutRange(mid, end, split, area);
            return;
        }
        auto *node = first->get();
        // A file can contribute color even if no pixel center hits it.
        if (!node->directory && qMin(screen.width(), screen.height()) <= flatSize)
            smallFiles.add(screen, (node->gone() ? removedColor : colors[node->ageBand]).rgb());
        const auto pixels = visible(screen);
        if (!pixels.isEmpty()) {
            bounds.insert(node, screen);
            if (!node->directory)
                tiles.append(Block{pixels, node});
            else if (pixels.width() >= 20 && pixels.height() >= 20)
                folderBlocks.append(Block{pixels, node});
        }
        if (node->directory)
            layoutRange(node->children.begin(), node->children.end(), 0, area);
    }

    static double minimumZoom(QSize viewport)
    {
        return 200.0 / qMax(viewport.width(), viewport.height());
    }

    double boundedOffset(double position, double length) const
    {
        // The map occupies the middle quarter of each workspace axis.
        // Center axes on which the viewport covers the entire workspace.
        const double map = length * zoom;
        const double center = (map - length) / 2;
        const double travel = qMax(0.0, (4 * map - length) / 2);
        return qBound(center - travel, position, center + travel);
    }

    void rebuild()
    {
        if (!isEnabled())
            return;
        offset.setX(boundedOffset(offset.x(), width()));
        offset.setY(boundedOffset(offset.y(), height()));
        background = {};
        bounds.clear();
        folderBlocks.clear();
        tiles.clear();
        colors = TextColors::modifiedPalette(palette().color(QPalette::Base));
        smallFiles.reset(size(), devicePixelRatioF());
        QRectF area(rect());
        if (tree->wholeDrive()) {
            const auto used = tree->capacity - tree->free;
            auto occupied = takePart(area, double(used) / tree->capacity);
            freeRect = visible(project(area));
            area = takePart(occupied, used ? double(used - tree->unknown()) / used : 0);
            unknownRect = visible(project(occupied));
        }
        filesArea = area;
        const auto &children = tree->root.children;
        layoutRange(children.begin(), children.end(), 0, area);
        changed();
        update();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        const auto old = event->oldSize();
        if (!old.isEmpty()) {
            if (zoom <= minimumZoom(old) || zoom < minimumZoom(size())) {
                zoom = minimumZoom(size());
                offset = QRectF(rect()).center() * (zoom - 1);
            } else {
                offset.rx() *= double(width()) / old.width();
                offset.ry() *= double(height()) / old.height();
            }
        }
        rebuild();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (panButton != Qt::NoButton)
            return;
        const auto steps = event->angleDelta().y() ? event->angleDelta().y() / 120.0
                                                    : event->pixelDelta().y() / 60.0;
        if (!steps)
            return;
        QToolTip::hideText();
        // A one-byte file can be a very thin strip beside a much larger sibling.
        const auto weight = tree->wholeDrive() ? qMax(tree->capacity, tree->root.bytes) : tree->root.bytes;
        const double maximum = qBound(16.0, double(weight), 0x1p40);
        const auto minimum = minimumZoom(size());
        const auto next = qBound(minimum, zoom * std::exp2(steps / 2), maximum);
        const auto anchor = event->position();
        if (next == minimum)
            offset = QRectF(rect()).center() * (minimum - 1);
        else
            offset = (offset + anchor) * (next / zoom) - anchor;
        zoom = qFuzzyCompare(next, 1.0) ? 1.0 : next;
        rebuild();
    }

    void paintBackground(QPainter &p) const
    {
        p.fillRect(rect(), QColor("#182637"));
        if (!isEnabled())
            return;
        if (tree->root.children.empty() && !tree->wholeDrive()) {
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter, tr("No file data to display"));
            return;
        }
        for (const auto &tile : tiles) {
            const auto area = bounds.value(tile.node);
            if (qMin(area.width(), area.height()) <= flatSize)
                continue;
            const auto *node = tile.node;
            const bool gone = node->gone();
            // Underpaint the fractional boundary shared with the small-file layer.
            const auto clipped = area.intersected(QRectF(rect())).toAlignedRect();
            fill(p, clipped, gone ? removedColor : colors[node->ageBand], area, node->shade);
            if (gone)
                p.fillRect(tile.rect, QBrush(QColor(70, 0, 10, 140), Qt::BDiagPattern));
        }
        smallFiles.paint(p);
        if (showLabels)
            paintNames(p);
        if (!freeRect.isEmpty()) {
            fill(p, freeRect, freeColor);
            if (showLabels)
                caption(p, freeRect, tr("Free space"), tree->free);
        }
        if (!unknownRect.isEmpty()) {
            fill(p, unknownRect, unknownColor);
            if (showLabels)
                caption(p, unknownRect, tr("Unknown"), tree->unknown());
        }
    }

    void outline(QPainter &p, SpaceNode *node, QColor color, bool dashed = false) const
    {
        const auto area = bounds.value(node);
        if (area.isEmpty())
            return;
        // One fixed stroke position for a node, regardless of depth or marks.
        const auto margin = qMin(1.5, qMin(area.width(), area.height()) / 4);
        const auto box = area.adjusted(margin, margin, -margin, -margin)
            .intersected(QRectF(rect()).adjusted(-10, -10, 10, 10));
        QPen border(QColor(15, 18, 22, 220), 3);
        QPen line(color, 2);
        if (dashed) {
            // Leave the parent's gold visible in the gaps on a shared edge.
            border.setDashPattern({3, 2});
            line.setDashPattern({4.5, 3});
        }
        p.setPen(border);
        p.drawRect(box);
        p.setPen(line);
        p.drawRect(box);
    }

    QString details(const SpaceNode *node) const
    {
        auto text = QDir::toNativeSeparators(node->path()) + u'\n';
        if (node->showAllocation())
            text += tr("Size: %1\nAllocated: %2").arg(exact(node->logicalBytes), exact(node->bytes));
        else
            text += exact(node->logicalBytes);
        if (node->modified.isValid())
            text += tr("\nModified %1").arg(node->modified.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        if (node->gone())
            text += tr("\nRemoved");
        return text;
    }

    void paintNames(QPainter &p) const
    {
        const auto fm = p.fontMetrics();
        const int height = fm.height() + 4;
        QRegion folders;
        const auto draw = [&](const Block &block) {
            const auto room = block.rect.adjusted(4, 4, -4, -4);
            if (room.height() < height || room.width() < 12 || block.node->gone())
                return;
            const auto suffix = QStringLiteral(" - ") + compactSize(block.node->bytes);
            const int nameWidth = room.width() - 10 - fm.horizontalAdvance(suffix);
            if (nameWidth <= 0)
                return;
            const auto &fullName = block.node->name;
            const auto name = fm.elidedText(fullName, Qt::ElideMiddle, nameWidth);
            if (name != fullName) {
                // Keep eight characters besides the ellipsis. Count a combined
                // character or an emoji as one, regardless of its UTF-16 length.
                QTextBoundaryFinder chars(QTextBoundaryFinder::Grapheme, name);
                for (int i = 0; i < 9; ++i)
                    if (chars.toNextBoundary() < 0)
                        return;
            }
            const auto label = name + suffix;
            const int width = fm.horizontalAdvance(label) + 10;
            const bool directory = block.node->directory;
            QRect box(room.topLeft(), QSize(width, height));
            if (directory) {
                // Parents precede children in the layout. Stack shared corners.
                while (folders.intersects(box)) {
                    box.translate(0, height + 3);
                    if (box.bottom() > room.bottom())
                        return;
                }
                folders += box;
            } else {
                box.moveCenter(room.center());
                if (folders.intersects(box))
                    return;
            }
            p.fillRect(box, directory ? QColor(255, 225, 0, 85) : QColor(170, 0, 10, 100));
            if (!directory) {
                p.setPen(QColor(0, 0, 0, 160));
                p.drawText(box.translated(0, 1), Qt::AlignCenter | Qt::TextSingleLine, label);
            }
            p.setPen(directory ? QColor(Qt::black) : QColor(Qt::white));
            p.drawText(box, Qt::AlignCenter | Qt::TextSingleLine, label);
        };
        for (const auto &block : folderBlocks)
            draw(block);
        for (const auto &tile : tiles)
            draw(tile);
    }

    void paintEvent(QPaintEvent *) override
    {
        if (background.isNull() || background.devicePixelRatio() != devicePixelRatioF()) {
            background = QPixmap(size() * devicePixelRatioF());
            background.setDevicePixelRatio(devicePixelRatioF());
            QPainter layer(&background);
            paintBackground(layer);
        }
        QPainter p(this);
        p.drawPixmap(0, 0, background);
        p.setRenderHint(QPainter::Antialiasing);
        const auto &highlight = preview.isEmpty() ? marks : preview;
        if (!preview.isEmpty())
            p.fillRect(rect(), QColor(8, 15, 27, 145));
        else if (current && !marks.contains(current))
            p.fillRect(visible(bounds.value(current)), QColor(255, 255, 255, 52));
        for (auto *node : highlight) {
            auto target = visible(bounds.value(node));
            if (target.isEmpty() && !preview.isEmpty()) {
                // A very small sibling may round below a pixel when fitting all marks.
                const auto center = project(worldRect(node)).center().toPoint();
                p.fillRect(QRect(center - QPoint(2, 2), QSize(5, 5)), QColor("#ff981a"));
                continue;
            }
            if (target.isEmpty())
                continue;
            p.fillRect(target, QColor(255, 126, 0, preview.isEmpty() ? 125 : 192));
            outline(p, node, QColor("#ff9922"));
        }
        if (!preview.isEmpty() || !current)
            return;
        for (auto *node = current->parent; node && node->parent; node = node->parent)
            outline(p, node, QColor("#b18b0d"));
        outline(p, current, current->directory ? QColor("#ffdf16") : QColor(Qt::white), true);
    }

    SpaceNode *fileAt(QPoint point) const
    {
        for (const auto &tile : tiles)
            if (tile.rect.contains(point))
                return tile.node;
        return nullptr;
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        auto *node = current;
        auto *file = current && !current->directory ? current : nullptr;
        if (event->reason() != QContextMenuEvent::Keyboard) {
            file = fileAt(event->pos());
            if (!file || file->gone())
                return;
            if (!current || !visible(bounds.value(current)).contains(event->pos()))
                node = file;
        }
        if (!node || node->gone())
            return;
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction(tr("Reveal in active pane"), this, [this, node] {
            if (!node->gone())
                emit dialog->revealRequested(QFileInfo(node->path()));
        });
        if (file) {
            menu->addSeparator();
            auto *trash = menu->addAction(tr("Move file to trash…"), this, [this, file] {
                requestRemoval({file}, false);
            });
            trash->setEnabled(QFile::supportsMoveToTrash());
            menu->addAction(tr("Permanently delete file…"), this, [this, file] {
                requestRemoval({file}, true);
            });
        }
        menu->popup(event->globalPos());
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::DevicePixelRatioChange) {
            if (tree && isEnabled())
                rebuild();
        }
        if (event->type() != QEvent::ToolTip || !isEnabled())
            return QWidget::event(event);
        auto *help = static_cast<QHelpEvent *>(event);
        auto *node = fileAt(help->pos());
        if (!node || panButton != Qt::NoButton) {
            QToolTip::hideText();
            return true;
        }
        QToolTip::showText(help->globalPos(), details(node), this, visible(bounds.value(node)));
        return true;
    }

    void toggle()
    {
        if (!current || current->gone())
            return;
        if (!marks.remove(current))
            marks.insert(current);
    }

    void select(SpaceNode *node, bool marking = false)
    {
        // The normal removal workflow accepts siblings from one directory.
        if (!current || !node || node->parent != current->parent)
            marks.clear();
        current = node;
        if (marking)
            toggle();
        changed();
        update();
    }

    SpaceNode *nextLevel(SpaceNode *file, bool marking) const
    {
        if (!file)
            return nullptr;
        // Walk out from the hit file until the two paths meet, then select
        // the next child of the deepest shared folder.
        QSet<SpaceNode *> branch{&tree->root};
        auto *level = marking && current ? current->parent : current;
        for (; level; level = level->parent)
            branch.insert(level);
        while (file->parent && !branch.contains(file->parent))
            file = file->parent;
        return file;
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (panButton != Qt::NoButton ||
            (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton))
            return;
        panButton = event->button();
        dragging = false;
        press = event->pos();
        pressOffset = offset;
        QToolTip::hideText();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (panButton == Qt::NoButton)
            return;
        const auto delta = event->pos() - press;
        if (!dragging && delta.manhattanLength() < QApplication::startDragDistance())
            return;
        dragging = true;
        setCursor(Qt::ClosedHandCursor);
        offset = pressOffset - delta;
        rebuild();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != panButton)
            return;
        panButton = Qt::NoButton;
        unsetCursor();
        if (event->button() == Qt::MiddleButton || dragging ||
            (event->pos() - press).manhattanLength() >= QApplication::startDragDistance())
            return;
        const bool marking = event->modifiers() & Qt::ControlModifier;
        auto *file = fileAt(event->pos());
        select(event->modifiers().testFlag(Qt::AltModifier) ? file : nextLevel(file, marking), marking);
    }

    void requestRemoval(QSet<SpaceNode *> targets, bool permanent)
    {
        if (!permanent && !QFile::supportsMoveToTrash())
            return;
        targets.removeIf([](SpaceNode *node) { return node->gone(); });
        if (targets.isEmpty())
            return;

        const auto *parent = (*targets.cbegin())->parent;
        QRectF extent;
        QList<QFileInfo> items;
        for (const auto *node : targets) {
            if (!parent || node->parent != parent)
                return;
            extent |= worldRect(node);
            items.append(QFileInfo(node->path()));
        }
        std::sort(items.begin(), items.end(), [](const auto &a, const auto &b) {
            return a.fileName() < b.fileName();
        });

        preview = std::move(targets);
        if (!QRectF(rect()).contains(project(extent))) {
            const auto fitScale = qMin(width() / extent.width(), height() / extent.height());
            zoom = qMin(zoom, qMax(1.0, 0.94 * fitScale));
            offset = extent.center() * zoom - QRectF(rect()).center();
            rebuild();
        } else {
            changed();
        }
        // The connected handler runs both confirmations synchronously.
        repaint();
        emit dialog->removeRequested(items, permanent);
        preview.clear();
        changed();
        update();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        const auto key = event->key();
        const bool shift = event->modifiers() & Qt::ShiftModifier;
        if (key == Qt::Key_Backspace && current)
            return select(current->parent == &tree->root ? nullptr : current->parent);
        if (key == Qt::Key_0)
            return fit();
        if (key == Qt::Key_Return || key == Qt::Key_Enter)
            return;
        const bool arrow = key >= Qt::Key_Left && key <= Qt::Key_Down;
        if (!current && (arrow || key == Qt::Key_Insert || key == Qt::Key_Space)) {
            for (const auto &child : tree->root.children) {
                if (bounds.contains(child.get())) {
                    select(child.get());
                    break;
                }
            }
            if (arrow && !shift)
                return;
        }
        if (!current)
            return QWidget::keyPressEvent(event);
        if (key == Qt::Key_F8 || key == Qt::Key_Delete) {
            requestRemoval(marks.isEmpty() ? QSet<SpaceNode *>{current} : marks,
                           key == Qt::Key_Delete && shift);
            return;
        }
        if (key == Qt::Key_Space || key == Qt::Key_Insert || arrow) {
            if (shift || key == Qt::Key_Space || key == Qt::Key_Insert)
                toggle();
            if (key != Qt::Key_Space)
                moveCursor(key);
            changed();
            update();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void moveCursor(int key)
    {
        const auto origin = visible(bounds.value(current)).center();
        const bool horizontal = key == Qt::Key_Left || key == Qt::Key_Right;
        const int sign = key == Qt::Key_Left || key == Qt::Key_Up ? -1 : 1;
        double best = INFINITY;
        auto *next = current;
        bool after = false;
        for (const auto &child : current->parent->children) {
            if (child.get() == current) {
                after = true;
                continue;
            }
            if (!bounds.contains(child.get()))
                continue;
            if (key == Qt::Key_Insert) {
                if (after) {
                    next = child.get();
                    break;
                }
                continue;
            }
            const auto d = visible(bounds.value(child.get())).center() - origin;
            const int along = sign * (horizontal ? d.x() : d.y());
            const int across = horizontal ? d.y() : d.x();
            const double score = along + 2.0 * std::abs(across);
            if (along > 0 && score < best) {
                next = child.get();
                best = score;
            }
        }
        current = next;
    }
};


namespace {

QString scanKey(const QString &directory)
{
    auto path = QDir(directory).absolutePath();
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    const auto id = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256);
    return QStringLiteral("spaceScans/") + QString::fromLatin1(id.toHex());
}

class ScanPanel final : public QWidget
{
public:
    ScanPanel(const QString &directory, const SpaceScanProgress &scan, QDialog *owner)
        : QWidget(owner)
    {
        auto *layout = new QVBoxLayout(this);
        auto *title = new QLabel(tr("Scanning folders…"), this);
        auto font = title->font();
        font.setBold(true);
        title->setFont(font);
        layout->addWidget(title);
        auto *current = new QLineEdit(this);
        current->setReadOnly(true);
        layout->addWidget(current);
        auto *counts = new QLabel(this);
        counts->setWordWrap(true);
        layout->addWidget(counts);
        auto *bar = new QProgressBar(this);
        bar->setRange(0, 0);
        bar->setTextVisible(false);
        layout->addWidget(bar);
        auto *reference = new QLabel(this);
        reference->setWordWrap(true);
        layout->addWidget(reference);
        auto *timing = new QLabel(this);
        timing->setWordWrap(true);
        layout->addWidget(timing);
        auto *stop = new QPushButton(tr("Cancel"), this);
        stop->setAutoDefault(false);
        connect(stop, &QPushButton::clicked, owner, &QDialog::reject);
        layout->addWidget(stop, 0, Qt::AlignRight);
        layout->addStretch();

        const auto previous = userSettings().value(scanKey(directory)).toMap();
        const auto files = previous.value("files").toLongLong();
        const auto folders = previous.value("folders").toLongLong();
        const auto bytes = previous.value("allocated", -1).toLongLong();
        QElapsedTimer elapsed;
        elapsed.start();
        auto refresh = [=, &scan] {
            QString path;
            {
                std::lock_guard lock(scan.mutex);
                path = scan.directory;
            }
            current->setText(QDir::toNativeSeparators(path.isEmpty() ? directory : path));
            const auto found = scan.files.load();
            const auto visited = scan.folders.load();
            const auto size = scan.bytes.load();
            counts->setText(tr("Files  %1     Folders  %2     Allocated  %3")
                .arg(formatByteCount(found), formatByteCount(visited), sizeText(size)));
            const auto ms = elapsed.elapsed();
            const auto seconds = ms / 1000;
            timing->setText(tr("Elapsed %1:%2     %3 files/s")
                .arg(seconds / 60, 2, 10, QChar('0')).arg(seconds % 60, 2, 10, QChar('0'))
                .arg(formatByteCount(ms ? qRound64(found * 1000.0 / ms) : 0)));

            const auto used = scan.driveUsed.load();
            const bool repeat = files + folders > 0;
            reference->setVisible(repeat || used > 0);
            if (repeat || used > 0) {
                const double fraction = repeat ? double(found + visited) / (files + folders)
                                               : double(size) / used;
                // The directory may have grown or shared blocks may be counted more than once.
                const int percent = int(qBound(0.0, 100 * fraction, 99.0));
                bar->setRange(0, 100);
                bar->setValue(percent);
                reference->setText(repeat
                    ? tr("%1% estimated     Last scan    Files  %2     Folders  %3")
                        .arg(percent).arg(formatByteCount(files), formatByteCount(folders))
                        + (bytes >= 0 ? tr("     Allocated  %1").arg(sizeText(bytes)) : QString())
                    : tr("%1% estimated     Drive space used: %2").arg(percent).arg(sizeText(used)));
            }
        };
        refresh();
        auto *timer = new QTimer(this);
        timer->setObjectName("spaceRefresh");
        connect(timer, &QTimer::timeout, this, refresh);
        timer->start(150);
    }
};

} // namespace

SpaceAnalyzer::SpaceAnalyzer(const QString &directory, QWidget *parent, SpaceTree::Now now)
    : QDialog(parent, Qt::Window), map_(new SpaceMap(this))
{
    setWindowTitle(tr("Inspect used space"));
    resize(940, 640);
    auto *layout = new QVBoxLayout(this);
    auto *header = new QHBoxLayout;
    layout->addLayout(header);
    auto *path = new QLineEdit(QDir::toNativeSeparators(directory), this);
    path->setReadOnly(true);
    header->addWidget(path, 1);
    auto *drive = new QLabel(this);
    drive->setTextFormat(Qt::PlainText);
    header->addWidget(drive);
    auto tree = std::make_shared<SpaceTree>();
    auto *scan = new ScanPanel(directory, tree->progress, this);
    layout->addWidget(scan, 1);
    auto *summary = new QLabel(this);
    summary->setWordWrap(true);
    auto *tools = new QToolBar(this);
    tools->setMovable(false);
    auto *labels = new QCheckBox(tr("Show labels"), tools);
    labels->setObjectName("spaceShowLabels");
    labels->setChecked(true);
    labels->setFocusPolicy(Qt::TabFocus);
    tools->addWidget(labels);
    connect(labels, &QCheckBox::toggled, map_, &SpaceMap::setShowLabels);
    auto *top = new QHBoxLayout;
    top->addWidget(summary, 1);
    top->addWidget(tools);
    layout->addLayout(top);
    layout->addWidget(map_, 1);
    auto *selection = new QHBoxLayout;
    layout->addLayout(selection);
    auto *selectedPath = new QLineEdit(this);
    selectedPath->setReadOnly(true);
    selectedPath->setObjectName("spaceSelection");
    selectedPath->setPlaceholderText(tr("Click a block to select it, then click again to select a child"));
    selection->addWidget(selectedPath, 1);
    auto *status = new QLabel(this);
    status->setTextFormat(Qt::PlainText);
    selection->addWidget(status);
    auto *hint = new QLabel(tr("Wheel to zoom   ·   Drag to pan   ·   Alt+click for file   ·   Backspace for parent   ·   "
                               "Ctrl+click or Insert to mark   ·   F8 / Delete to trash"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    const QList<QWidget *> results{summary, tools, map_, selectedPath, status, hint};
    for (auto *widget : results)
        widget->hide();
    map_->tree = tree;
    map_->changed = [=] {
        const auto *folder = &tree->root;
        const auto removed = folder->removedBytes;
        auto text = tr("Total   %1").arg(exact(folder->bytes - removed));
        if (removed)
            text += tr("     Removed (striped)   %1").arg(sizeText(removed));
        if (tree->errors)
            text += tr("     Unreadable entries   %1").arg(tree->errors);
        if (tree->wholeDrive() && tree->unknown())
            text += tr("     Unknown   %1").arg(sizeText(tree->unknown()));
        if (tree->wholeDrive() && folder->bytes > tree->capacity - tree->free)
            text += tr("     Counted allocations exceed drive usage by %1").arg(sizeText(folder->bytes - (tree->capacity - tree->free)));
        summary->setText(text);
        QString details;
        if (!map_->preview.isEmpty()) {
            const auto *node = *map_->preview.cbegin();
            selectedPath->setText(QDir::toNativeSeparators(
                map_->preview.size() == 1 ? node->path() : node->parent->path()));
            qint64 bytes = 0;
            for (auto *target : map_->preview)
                bytes += target->bytes - target->removedBytes;
            status->setText(tr("For removal   %1   ·   %2").arg(map_->preview.size()).arg(sizeText(bytes)));
            return;
        }
        if (!map_->marks.isEmpty()) {
            qint64 bytes = 0;
            for (auto *node : map_->marks)
                bytes += node->bytes - node->removedBytes;
            details = tr("%1 marked (%2)     ").arg(map_->marks.size()).arg(sizeText(bytes));
        }
        if (auto *node = map_->current) {
            selectedPath->setText(QDir::toNativeSeparators(node->path()));
            if (node->gone())
                details += tr("Removed   %1").arg(sizeText(node->bytes));
            else if (node->removedBytes)
                details += tr("%1 remaining of %2").arg(sizeText(node->bytes - node->removedBytes), sizeText(node->bytes));
            else
                details += sizeText(node->showAllocation() ? node->bytes : node->logicalBytes);
        } else {
            selectedPath->clear();
        }
        status->setText(details);
    };

    auto cancel = std::make_shared<std::atomic_bool>(false);
    connect(this, &QObject::destroyed, [cancel] { *cancel = true; });
    connect(this, &QDialog::finished, [cancel] { *cancel = true; });
    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [=] {
        if (*cancel)
            return;
        if (!tree->slowFolders.empty()) {
            auto settings = userSettings();
            for (const auto &totals : tree->slowFolders) {
                settings.setValue(scanKey(totals.path), QVariantMap{
                    {"files", totals.files}, {"folders", totals.folders}, {"allocated", totals.bytes}});
            }
            tree->slowFolders.clear();
        }
        scan->hide();
        scan->deleteLater();
        for (auto *widget : results)
            widget->show();
        drive->setText(tree->capacity
            ? tr("%1   %2 free / %3 total").arg(QDir::toNativeSeparators(tree->volume), sizeText(tree->free), sizeText(tree->capacity))
            : tr("Drive capacity unavailable"));
        map_->changed();
        layout->activate();
        map_->start();
    });
    watcher->setFuture(QtConcurrent::run([directory, tree, cancel, now] {
        tree->scan(directory, *cancel, now);
    }));
}

void SpaceAnalyzer::markRemoved(const QSet<QString> &paths)
{
    map_->removed(paths);
}
