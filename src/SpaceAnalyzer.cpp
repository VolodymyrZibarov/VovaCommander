#include "SpaceAnalyzer.h"
#include "SpaceTree.h"
#include "FileSize.h"

#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {

QString sizeText(qint64 bytes)
{
    return QLocale::c().formattedDataSize(bytes, 2);
}

QString exact(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 bytes").arg(bytes);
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

struct Tile
{
    QRect rect;
    SpaceNode *node;
    int group;
};

const QColor removedColor("#b54050");
const QColor freeColor("#53606e");
const QColor unknownColor("#886e52");

void fill(QPainter &p, const QRect &rect, QColor base)
{
    QLinearGradient gradient(rect.topLeft(), rect.bottomRight());
    gradient.setColorAt(0, base.darker(135));
    gradient.setColorAt(0.36, base.lighter(145));
    gradient.setColorAt(0.58, base);
    gradient.setColorAt(1, base.darker(175));
    p.fillRect(rect, gradient);
    if (rect.width() > 2 && rect.height() > 2) {
        p.setPen(QColor(0, 0, 0, 85));
        p.drawRect(rect.adjusted(0, 0, -1, -1));
    }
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
    SpaceNode *folder = nullptr;
    std::function<void()> changed;
    QSet<SpaceNode *> marks;
    SpaceNode *current = nullptr;

    void navigate(SpaceNode *next, SpaceNode *focus = nullptr)
    {
        setEnabled(true);
        folder = next;
        current = focus;
        marks.clear();
        rebuild();
        setFocus();
    }

    void up()
    {
        if (folder && folder->parent)
            navigate(folder->parent, folder);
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
        background = {};
        marks.removeIf([](SpaceNode *node) { return node->gone(); });
        changed();
        update();
    }

private:
    SpaceAnalyzer *dialog;
    QHash<SpaceNode *, QHash<QString, SpaceNode *>> lookup;
    QList<Block> blocks;
    QList<Tile> tiles;
    QList<QRect> folders;
    QRect freeRect, unknownRect;
    QPixmap background;

    using Iterator = std::vector<std::unique_ptr<SpaceNode>>::const_iterator;

    void layoutRange(Iterator first, Iterator end, qint64 offset, QRectF area, int group)
    {
        const QRect pixels = area.toRect();
        if (first == end || pixels.isEmpty())
            return;
        if (end - first > 1) {
            const auto total = (*(end - 1))->cumulative - offset;
            auto mid = std::lower_bound(first, end - 1, offset + total / 2,
                [](const auto &node, qint64 value) { return node->cumulative < value; });
            if (mid == first || (*mid)->cumulative - offset - total / 2 <
                                total / 2 - ((*(mid - 1))->cumulative - offset))
                ++mid;
            if (mid == end)
                --mid;
            const auto split = (*(mid - 1))->cumulative;
            const auto left = takePart(area, double(split - offset) / total);
            layoutRange(first, mid, offset, left, group);
            layoutRange(mid, end, split, area, group);
            return;
        }
        auto *node = first->get();
        if (group < 0) {
            group = int(blocks.size());
            blocks.append(Block{pixels, node});
        }
        if (node->directory) {
            layoutRange(node->children.begin(), node->children.end(), 0, area, group);
            if (pixels.width() >= 8 && pixels.height() >= 8 && (folders.isEmpty() || folders.last() != pixels))
                folders.append(pixels);
        } else
            tiles.append(Tile{pixels, node, group});
    }

    void rebuild()
    {
        if (!folder)
            return;
        background = {};
        blocks.clear();
        tiles.clear();
        folders.clear();
        freeRect = unknownRect = {};
        QRectF area(rect());
        if (folder == &tree->root && tree->wholeDrive()) {
            const auto used = tree->capacity - tree->free;
            auto occupied = takePart(area, double(used) / tree->capacity);
            freeRect = area.toRect();
            area = takePart(occupied, used ? double(used - tree->unknown()) / used : 0);
            unknownRect = occupied.toRect();
        }
        layoutRange(folder->children.begin(), folder->children.end(), 0, area, -1);
        QSet<SpaceNode *> visible;
        for (const auto &block : std::as_const(blocks))
            visible.insert(block.node);
        marks.intersect(visible);
        if (!visible.contains(current))
            current = blocks.isEmpty() ? nullptr : blocks.first().node;
        changed();
        update();
    }

    void resizeEvent(QResizeEvent *) override { rebuild(); }

    void paintBackground(QPainter &p) const
    {
        p.fillRect(rect(), QColor("#182637"));
        if (!folder)
            return;
        if (tiles.isEmpty() && freeRect.isEmpty() && unknownRect.isEmpty()) {
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter, tr("No file data to display"));
            return;
        }
        for (const auto &tile : tiles) {
            static const QColor colors[] = {
                QColor("#166eb2"), QColor("#158576"), QColor("#8052b2"), QColor("#c37821"),
                QColor("#3061a2"), QColor("#659038"), QColor("#a54788"), QColor("#148ba8")
            };
            const auto color = colors[tile.group % 8].lighter(85 + int(qHash(tile.node->name, 0) % 36));
            fill(p, tile.rect, tile.node->gone() ? removedColor : color);
        }
        // A second, broader highlight ties nested files into a visible directory.
        for (const auto &r : folders) {
            QLinearGradient shade(r.topLeft(), r.bottomRight());
            shade.setColorAt(0, QColor(0, 0, 0, 80));
            shade.setColorAt(0.4, QColor(255, 255, 255, 40));
            shade.setColorAt(1, QColor(0, 0, 0, 100));
            p.fillRect(r, shade);
        }
        for (const auto &block : blocks) {
            const auto r = block.rect;
            if (r.width() > 3 && r.height() > 3) {
                p.setPen(QColor("#112031"));
                p.drawRect(r.adjusted(0, 0, -1, -1));
            }
        }
        if (!freeRect.isEmpty()) {
            fill(p, freeRect, freeColor);
            caption(p, freeRect, tr("Free space"), tree->free);
        }
        if (!unknownRect.isEmpty()) {
            fill(p, unknownRect, unknownColor);
            caption(p, unknownRect, tr("Unknown"), tree->unknown());
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        // Cursor and mark changes should not redraw thousands of gradients.
        if (background.isNull() || background.devicePixelRatio() != devicePixelRatioF()) {
            background = QPixmap(size() * devicePixelRatioF());
            background.setDevicePixelRatio(devicePixelRatioF());
            QPainter layer(&background);
            paintBackground(layer);
        }
        QPainter p(this);
        p.drawPixmap(0, 0, background);
        for (const auto &block : std::as_const(blocks)) {
            const auto r = block.rect;
            if (marks.contains(block.node) || current == block.node) {
                p.save();
                p.setClipRect(r);
                if (marks.contains(block.node)) {
                    p.setPen(QPen(QColor("#ffb632"), 4));
                    p.drawRect(r.adjusted(2, 2, -2, -2));
                }
                if (current == block.node) {
                    p.setPen(QPen(Qt::white, 2, Qt::DashLine));
                    p.drawRect(r.adjusted(1, 1, -1, -1));
                }
                p.restore();
            }
        }
    }

    SpaceNode *hit(QPoint point) const
    {
        for (const auto &block : blocks)
            if (block.rect.contains(point))
                return block.node;
        return nullptr;
    }

    SpaceNode *detailAt(QPoint point) const
    {
        for (const auto &tile : tiles) {
            const auto r = tile.rect;
            if (r.width() > 10 && r.height() > 10 &&
                r.adjusted(r.width()/4, r.height()/4, -r.width()/4, -r.height()/4).contains(point))
                return tile.node;
        }
        return hit(point);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        auto *node = event->reason() == QContextMenuEvent::Keyboard ? current : detailAt(event->pos());
        if (!node || node->gone())
            return;

        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction(tr("Reveal in active pane"), this, [this, node] {
            if (!node->gone())
                emit dialog->revealRequested(QFileInfo(node->path()));
        });
        menu->popup(event->globalPos());
    }

    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip || !folder)
            return QWidget::event(event);
        auto *help = static_cast<QHelpEvent *>(event);
        const auto point = help->pos();
        QString text;
        if (auto *node = detailAt(point)) {
            text = QDir::toNativeSeparators(node->path()) + u'\n' + exact(node->bytes);
            if (node->gone())
                text += tr("\nRemoved");
            else if (node->removedBytes)
                text += tr("\nRemoved %1").arg(exact(node->removedBytes));
        } else if (freeRect.contains(point))
            text = tr("Free space\n%1").arg(exact(tree->free));
        else if (unknownRect.contains(point))
            text = tr("Unknown\n%1").arg(exact(tree->unknown()));
        QToolTip::showText(help->globalPos(), text, this);
        return true;
    }

    void toggle()
    {
        if (!current || current->gone())
            return;
        if (!marks.remove(current))
            marks.insert(current);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (!folder || event->button() != Qt::LeftButton)
            return;
        current = hit(event->pos());
        if (event->modifiers() & Qt::ControlModifier)
            toggle();
        changed();
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        auto *node = hit(event->pos());
        if (event->button() == Qt::LeftButton && node && node->directory)
            navigate(node);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        const auto key = event->key();
        const bool shift = event->modifiers() & Qt::ShiftModifier;
        if (key == Qt::Key_Backspace)
            return up();
        if (!current && !blocks.isEmpty() && key >= Qt::Key_Left && key <= Qt::Key_Down) {
            current = blocks.first().node;
            changed();
            update();
            return;
        }
        if (!current && marks.isEmpty())
            return QWidget::keyPressEvent(event);
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (current && current->directory)
                navigate(current);
            return;
        }
        if (key == Qt::Key_F8 || key == Qt::Key_Delete) {
            const bool permanent = key == Qt::Key_Delete && shift;
            if (!permanent && !QFile::supportsMoveToTrash())
                return;
            QList<QFileInfo> items;
            for (const auto &child : folder->children) {
                if ((marks.isEmpty() ? child.get() == current : marks.contains(child.get())) && !child->gone())
                    items.append(QFileInfo(child->path()));
            }
            if (!items.isEmpty())
                emit dialog->removeRequested(items, permanent);
            return;
        }
        if (key == Qt::Key_Space || key == Qt::Key_Insert || (key >= Qt::Key_Left && key <= Qt::Key_Down)) {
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
        auto it = std::find_if(blocks.cbegin(), blocks.cend(), [this](const Block &b) { return b.node == current; });
        if (it == blocks.cend())
            return;
        if (key == Qt::Key_Insert) {
            if (++it != blocks.cend())
                current = it->node;
            return;
        }
        const bool horizontal = key == Qt::Key_Left || key == Qt::Key_Right;
        const int sign = key == Qt::Key_Left || key == Qt::Key_Up ? -1 : 1;
        double best = INFINITY;
        for (const auto &block : blocks) {
            const auto d = block.rect.center() - it->rect.center();
            const int along = sign * (horizontal ? d.x() : d.y());
            const int across = horizontal ? d.y() : d.x();
            const double score = along + 2.0 * std::abs(across);
            if (along > 0 && score < best) {
                current = block.node;
                best = score;
            }
        }
    }
};

SpaceAnalyzer::SpaceAnalyzer(const QString &directory, QWidget *parent)
    : QDialog(parent), map_(new SpaceMap(this))
{
    setWindowTitle(tr("Analyze used space"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    resize(940, 640);
    auto *layout = new QVBoxLayout(this);
    auto *header = new QHBoxLayout;
    layout->addLayout(header);
    auto *up = new QPushButton(tr("Up"), this);
    up->setAutoDefault(false);
    up->setEnabled(false);
    up->setToolTip(tr("Parent folder (Backspace)"));
    connect(up, &QPushButton::clicked, map_, &SpaceMap::up);
    header->addWidget(up);
    auto *path = new QLineEdit(QDir::toNativeSeparators(directory), this);
    path->setReadOnly(true);
    header->addWidget(path, 1);
    auto *drive = new QLabel(this);
    drive->setTextFormat(Qt::PlainText);
    header->addWidget(drive);
    auto *summary = new QLabel(tr("Collecting file sizes…"), this);
    summary->setWordWrap(true);
    layout->addWidget(summary);
    auto *progress = new QProgressBar(this);
    progress->setRange(0, 0);
    layout->addWidget(progress);
    layout->addWidget(map_, 1);
    auto *status = new QLabel(this);
    status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(status);
    auto *hint = new QLabel(tr("Enter to open folder   ·   Backspace to go up   ·   Insert, Shift+arrows or Ctrl+click to mark   ·   F8 / Delete to trash   ·   Shift+Delete to delete permanently"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto tree = std::make_shared<SpaceTree>();
    map_->tree = tree;
    map_->changed = [=] {
        const auto *folder = map_->folder;
        up->setEnabled(folder->parent);
        path->setText(QDir::toNativeSeparators(folder->path()));
        const auto removed = folder->gone() ? folder->bytes : folder->removedBytes;
        auto text = tr("Files   %1").arg(exact(folder->bytes - removed));
        if (removed)
            text += tr("     Removed (red)   %1").arg(sizeText(removed));
        if (tree->errors)
            text += tr("     Unreadable entries   %1").arg(tree->errors);
        if (folder == &tree->root && tree->wholeDrive() && tree->unknown())
            text += tr("     Unknown   %1").arg(sizeText(tree->unknown()));
        if (folder == &tree->root && tree->wholeDrive() && folder->bytes > tree->capacity - tree->free)
            text += tr("     Logical sizes exceed drive usage by %1").arg(sizeText(folder->bytes - (tree->capacity - tree->free)));
        summary->setText(text);
        QString details;
        if (!map_->marks.isEmpty()) {
            qint64 bytes = 0;
            for (auto *node : map_->marks)
                bytes += node->bytes - node->removedBytes;
            details = tr("%1 marked (%2)     ").arg(map_->marks.size()).arg(sizeText(bytes));
        }
        if (auto *node = map_->current) {
            details += node->name + QStringLiteral("   ");
            if (node->gone())
                details += tr("Removed   %1").arg(sizeText(node->bytes));
            else if (node->removedBytes)
                details += tr("%1 remaining of %2").arg(sizeText(node->bytes - node->removedBytes), sizeText(node->bytes));
            else
                details += sizeText(node->bytes);
        }
        status->setText(status->fontMetrics().elidedText(details, Qt::ElideMiddle, status->width()));
    };

    auto cancel = std::make_shared<std::atomic_bool>(false);
    connect(this, &QObject::destroyed, [cancel] { *cancel = true; });
    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [=] {
        progress->hide();
        drive->setText(tree->capacity
            ? tr("%1   %2 free / %3 total").arg(QDir::toNativeSeparators(tree->volume), sizeText(tree->free), sizeText(tree->capacity))
            : tr("Drive capacity unavailable"));
        layout->activate();
        map_->navigate(&tree->root);
    });
    watcher->setFuture(QtConcurrent::run([directory, tree, cancel] { tree->scan(directory, *cancel); }));
}

void SpaceAnalyzer::markRemoved(const QSet<QString> &paths)
{
    map_->removed(paths);
}
