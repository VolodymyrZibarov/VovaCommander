#include "FileCompare.h"
#include "AppFonts.h"
#include "NetworkTask.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QTableView>
#include <QVBoxLayout>
#include <algorithm>
#include <array>

namespace {
constexpr int maxFiles = 5;
using Row = std::array<int, maxFiles>; // One-based source line numbers; zero is a gap.

struct Comparison {
    QList<QStringList> texts;
    std::array<bool, maxFiles> noNewline{};
    QList<Row> rows;
    QList<int> changes;
    QString error;

    bool matches(int row, const QString &text) const
    {
        for (int i = 0; i < texts.size(); ++i) {
            const int line = rows[row][i];
            if (line && texts[i][line - 1] == text)
                return true;
        }
        return false;
    }

    bool missingEnding(int column, int line) const
    {
        return noNewline[column] && line == texts[column].size();
    }

    bool append(const QStringList &lines, const CancellationCheck &canceled);
};

// Myers' shortest edit path. Each frontier stores the furthest row reached
// after d edits, indexed by the number of deletions. Match against any
// previous column so an insertion shared by later files occupies one row.
bool Comparison::append(const QStringList &lines, const CancellationCheck &canceled)
{
    const int column = texts.size();
    const int n = rows.size(), m = lines.size();
    if (!n || !m) {
        for (int i = 1; i <= m; ++i) {
            Row row{};
            row[column] = i;
            rows.append(row);
        }
        texts.append(lines);
        return true;
    }

    QList<QList<int>> trace;
    // Bound trace storage to about 32 MiB even for unrelated inputs.
    for (int d = 0; d <= 4096; ++d) {
        if (canceled())
            return false;
        QList<int> frontier(d + 1);
        for (int k = 0; k <= d; ++k) {
            int x = 0;
            if (d) {
                const auto &prev = trace.last();
                x = std::max(k ? prev[k - 1] + 1 : -1, k < d ? prev[k] : -1);
            }
            int y = x + d - 2 * k;
            while (x < n && y < m && matches(x, lines[y])) {
                ++x;
                ++y;
            }
            frontier[k] = x;
            if (x != n || y != m)
                continue;

            // Walk back to recover equal rows. Pair replacements in each
            // unmatched span, padding only the shorter side with gaps.
            QList<QPair<int, int>> anchors{{n, m}};
            int deletions = k;
            for (int step = d; step >= 0; --step) {
                int px = 0, py = 0;
                if (step) {
                    const auto &prev = trace[step - 1];
                    if (deletions && (deletions == step || prev[deletions - 1] + 1 >= prev[deletions]))
                        --deletions;
                    px = prev[deletions];
                    py = px + step - 1 - 2 * deletions;
                }
                while (x > px && y > py) {
                    --x;
                    --y;
                    anchors.append({x, y});
                }
                x = px;
                y = py;
            }
            QList<Row> merged;
            for (auto it = anchors.crbegin(); it != anchors.crend(); ++it) {
                const auto [endX, endY] = *it;
                while (x < endX || y < endY) {
                    Row row = x < endX ? rows[x++] : Row{};
                    if (y < endY)
                        row[column] = ++y;
                    merged.append(row);
                }
                if (x < n) {
                    Row row = rows[x++];
                    row[column] = ++y;
                    merged.append(row);
                }
            }
            rows.swap(merged);
            texts.append(lines);
            return true;
        }
        trace.append(std::move(frontier));
    }
    error = QStringLiteral("Too many differences to align. Try smaller text files.");
    return false;
}

Comparison readFiles(const QFileInfoList &files, const CancellationCheck &canceled)
{
    Comparison result;
    for (const auto &info : files) {
        QFile file(info.absoluteFilePath());
        constexpr int limit = 8 * 1024 * 1024;
        const bool opened = file.open(QIODevice::ReadOnly);
        auto bytes = opened ? file.read(limit + 1) : QByteArray();
        QString reason;
        if (!opened || file.error() != QFileDevice::NoError)
            reason = file.errorString();
        else if (bytes.size() > limit || bytes.count('\n') + !bytes.endsWith('\n') > 100000)
            reason = QStringLiteral("The limit per file is 8 MiB and 100,000 lines.");
        else if (bytes.contains('\0') || !bytes.isValidUtf8())
            reason = QStringLiteral("Choose UTF-8 text files.");
        if (!reason.isEmpty()) {
            result.error = info.absoluteFilePath() + u'\n' + reason;
            return result;
        }
        QString text = QString::fromUtf8(bytes);
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        QStringList lines = text.split(u'\n');
        if (lines.last().isEmpty())
            lines.removeLast();
        else
            result.noNewline[result.texts.size()] = true;
        if (!result.append(lines, canceled))
            return result;
    }
    for (int r = 0; r < result.rows.size(); ++r) {
        const Row &row = result.rows[r];
        for (int c = 1; c < files.size(); ++c) {
            if (!row[0] || !row[c] || result.texts[0][row[0] - 1] != result.texts[c][row[c] - 1]
                || result.missingEnding(0, row[0]) != result.missingEnding(c, row[c])) {
                result.changes.append(r);
                break;
            }
        }
    }
    return result;
}

class CompareModel final : public QAbstractTableModel
{
public:
    CompareModel(QObject *parent, const QFileInfoList &files, const Comparison &result)
        : QAbstractTableModel(parent), files_(files), result_(result) {}

    int rowCount(const QModelIndex & = {}) const override { return result_.rows.size(); }
    int columnCount(const QModelIndex & = {}) const override { return files_.size(); }

    void setCurrentRow(int row)
    {
        const int old = current_;
        current_ = row;
        for (int r : {old, row})
            if (r >= 0)
                emit dataChanged(index(r, 0), index(r, columnCount() - 1));
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation == Qt::Horizontal) {
            if (role == Qt::DisplayRole)
                return files_[section].fileName();
            if (role == Qt::ToolTipRole)
                return files_[section].absoluteFilePath();
        }
        return {};
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        const int c = index.column(), r = index.row();
        const int line = result_.rows[r][c];
        if (role == Qt::BackgroundRole) {
            const bool dark = QApplication::palette().base().color().lightness() < 128;
            if (!line)
                return QColor(dark ? "#343a42" : "#e6ebf0");
            if (std::binary_search(result_.changes.begin(), result_.changes.end(), r)) {
                if (r == current_)
                    return QColor(dark ? "#135669" : "#b2eafa");
                return QColor(dark ? "#60451d" : "#ffedbb");
            }
        }
        if (!line)
            return {};
        if (role != Qt::ToolTipRole && role != Qt::DisplayRole)
            return {};
        QString value = result_.texts[c][line - 1];
        if (result_.missingEnding(c, line))
            value += QStringLiteral("  [no final newline]");
        if (role == Qt::ToolTipRole)
            return value.toHtmlEscaped().prepend("<pre>").append("</pre>");
        return QStringLiteral("%1 │ ").arg(line, QString::number(result_.texts[c].size()).size()) + value;
    }

private:
    QFileInfoList files_;
    Comparison result_;
    int current_ = -1;
};

class CompareTable final : public QTableView
{
public:
    using QTableView::QTableView;
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTableView::resizeEvent(event);
        if (model() && event->size().width() != event->oldSize().width()) {
            const int count = model()->columnCount();
            for (int c = 0; c < count; ++c)
                setColumnWidth(c, qMax(170, viewport()->width() / count));
        }
    }
};

void showComparison(QWidget *owner, const QFileInfoList &files, const Comparison &result)
{
    QDialog dialog(owner, Qt::Window | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint);
    dialog.setWindowTitle(QStringLiteral("Compare files"));
    dialog.resize(QSize(1180, 700).boundedTo(owner->screen()->availableSize() * 0.9));
    auto *layout = new QVBoxLayout(&dialog);
    auto *bar = new QHBoxLayout;
    layout->addLayout(bar);
    auto *previous = new QPushButton(QStringLiteral("↑  Previous"), &dialog);
    auto *next = new QPushButton(QStringLiteral("↓  Next"), &dialog);
    auto *status = new QLabel(&dialog);
    bar->addWidget(previous);
    bar->addWidget(next);
    bar->addSpacing(8);
    bar->addWidget(status);
    bar->addStretch();
    bar->addWidget(new QLabel(QStringLiteral("Missing lines have no number"), &dialog));

    auto *table = new CompareTable(&dialog);
    layout->addWidget(table);
    auto *model = new CompareModel(table, files, result);
    table->setModel(model);
    table->setFont(AppFonts::preview());
    table->setWordWrap(false);
    table->setShowGrid(false);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->verticalHeader()->hide();
    table->verticalHeader()->setMinimumSectionSize(1);
    table->verticalHeader()->setDefaultSectionSize(table->fontMetrics().height() + 6);
    auto *header = table->horizontalHeader();
    header->setFont(dialog.font());
    header->setMinimumSectionSize(110);
    const auto &changes = result.changes;
    const auto update = [&] {
        const int row = table->currentIndex().row();
        model->setCurrentRow(row);
        auto pos = std::lower_bound(changes.begin(), changes.end(), row);
        previous->setEnabled(pos != changes.begin());
        next->setEnabled(!changes.isEmpty() && row < changes.last());
        if (changes.isEmpty())
            status->setText(QStringLiteral("Files are identical"));
        else if (pos != changes.end() && *pos == row)
            status->setText(QStringLiteral("Changed line %1 of %2").arg(pos - changes.begin() + 1).arg(changes.size()));
        else
            status->setText(QStringLiteral("Changed lines: %1").arg(changes.size()));
    };
    const auto jump = [table](int row) {
        const auto index = table->model()->index(row, 0);
        table->setCurrentIndex(index);
        table->scrollTo(index, QAbstractItemView::PositionAtCenter);
    };
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentRowChanged, &dialog, update);
    QObject::connect(previous, &QPushButton::clicked, &dialog, [&] {
        const auto pos = std::lower_bound(changes.begin(), changes.end(), table->currentIndex().row());
        if (pos != changes.begin())
            jump(*std::prev(pos));
    });
    QObject::connect(next, &QPushButton::clicked, &dialog, [&] {
        const auto pos = std::upper_bound(changes.begin(), changes.end(), table->currentIndex().row());
        if (pos != changes.end())
            jump(*pos);
    });
    if (!changes.isEmpty())
        jump(changes.first());
    update();
    table->setFocus();
    dialog.exec();
}
} // namespace

bool canCompareFiles(const QFileInfoList &files)
{
    return files.size() >= 2 && files.size() <= maxFiles &&
           std::all_of(files.begin(), files.end(), [](const QFileInfo &f) { return f.isFile(); });
}

void compareFiles(QWidget *owner, const QFileInfoList &files)
{
    if (!canCompareFiles(files))
        return;
    startTask<Comparison>(owner, QStringLiteral("Comparing files…"),
        [files](const CancellationCheck &cancel) { return readFiles(files, cancel); },
        [owner, files](const Comparison &result) {
            if (!result.error.isEmpty())
                QMessageBox::warning(owner, QStringLiteral("Compare files"), result.error);
            else
                showComparison(owner, files, result);
        });
}
