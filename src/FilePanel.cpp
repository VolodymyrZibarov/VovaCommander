#include "FilePanel.h"
#include "AppColors.h"
#include "TextColors.h"
#include "AppFonts.h"
#include "PaneIntegration.h"

#include "DirectoryScan.h"
#include "DirectoryWatch.h"
#include "DriveBar.h"
#include "FilePrograms.h"
#include "FileNames.h"
#include "FolderReader.h"
#include "MultiRename.h"
#include "FileAttributes.h"
#include "FileSize.h"
#include "NetworkTask.h"
#ifdef Q_OS_LINUX
#include "LinuxNetwork.h"
#include "LinuxVolumes.h"
#include "ServerDialog.h"
#endif
#include "UserSettings.h"
#include "ZipBrowser.h"
#ifdef Q_OS_WIN
#include "WindowsFileIcons.h"
#endif

#include <QApplication>
#include <QCheckBox>
#include <QCollator>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QInputDialog>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <algorithm>
#include <filesystem>
#include <QFile>
#include <QFileSystemModel>
#include <QFont>
#include <QFrame>
#include <QFutureWatcher>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcess>
#include <QPromise>
#include <QProgressDialog>
#include <QSortFilterProxyModel>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QThread>
#include <QTimer>
#include <QTreeView>
#include <QValidator>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <optional>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#endif

struct DirectorySnapshot
{
    QString path;
    QList<QFileInfo> items;
    bool network = false;
    QString error;
    QStringList networkNames;
    QStringList attributes;
    QString loginAddress;
    QList<ItemDetails> details;
};

namespace {

bool includeExternalSizes(QWidget *parent, const QString &folder)
{
    QMessageBox box(QMessageBox::Question, QStringLiteral("Folder size"),
                    QStringLiteral("%1 links to items outside the folder. Include their sizes?")
                        .arg(QDir::toNativeSeparators(folder)),
                    QMessageBox::Yes | QMessageBox::No, parent);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    auto *remember = new QCheckBox(QStringLiteral("Don't ask again"));
    box.setCheckBox(remember);
    const bool include = box.exec() == QMessageBox::Yes;
    if (remember->isChecked() && box.clickedButton())
        userSettings().setValue(folderSizeLinksKey, include ? QStringLiteral("include") : QStringLiteral("exclude"));
    return include;
}

constexpr int VirtualFolderRole = Qt::UserRole + 51;
constexpr int ArchiveSizeRole = Qt::UserRole + 52;
constexpr int FileInfoRole = Qt::UserRole + 50;
constexpr int ReadFailureRole = Qt::UserRole + 53;
constexpr int AttributesRole = Qt::UserRole + 57;
#ifdef Q_OS_LINUX
const auto attributeSample = QStringLiteral("drwxrwxrwx");
#else
const auto attributeSample = QStringLiteral("rahs");
#endif
constexpr int attrColumn = static_cast<int>(FilePanel::SortColumn::Attributes);
constexpr int NetworkTargetRole = Qt::UserRole + 56;
constexpr int ModifiedRole = Qt::UserRole + 58;
constexpr int DetailsRole = Qt::UserRole + 59;
constexpr int ExecutableRole = Qt::UserRole + 54;
#ifdef Q_OS_LINUX
constexpr int SymbolicLinkRole = Qt::UserRole + 55;
#endif
constexpr qsizetype newVisit = -1;
constexpr qsizetype resetHistory = -2;

Qt::SortOrder initialSortOrder(FilePanel::SortColumn column)
{
    return column == FilePanel::SortColumn::Size || column == FilePanel::SortColumn::Modified
        ? Qt::DescendingOrder : Qt::AscendingOrder;
}

#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
class LocalFileModel final : public QFileSystemModel
{
public:
    using QFileSystemModel::QFileSystemModel;

    int columnCount(const QModelIndex &parent = {}) const override
    {
        return QFileSystemModel::columnCount(parent) ? attrColumn + 1 : 0;
    }
};
#else
using LocalFileModel = QFileSystemModel;
#endif

class PathLabel final : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(contentsRect(), Qt::AlignLeft | Qt::AlignVCenter,
                         fontMetrics().elidedText(text(), Qt::ElideMiddle, contentsRect().width()));
    }
};

class FileTreeView final : public QTreeView
{
public:
    using QTreeView::QTreeView;

    void configureColumnSizing()
    {
        window()->installEventFilter(this);
        header()->setStretchLastSection(false);
        header()->setSectionResizeMode(QHeaderView::Interactive);
        header()->viewport()->installEventFilter(this);
        verticalScrollBar()->installEventFilter(this);
        connect(header(), &QHeaderView::sectionResized, this, [this] {
            if (!headerInteraction_ || applyingColumnWidths_ || columnFractions_.isEmpty())
                return;
            manualColumnWidths_ = true;
            const double scale = columnScale_;
            const int available = viewport()->width();
            if (available <= 0)
                return;
            for (int column = 0; column < columnFractions_.size(); ++column) {
                if (!isColumnHidden(column))
                    columnFractions_[column] = columnWidth(column) / (available * scale);
            }
        });
    }

    void fitFolderColumns()
    {
        updateAttributeVisibility();
        if (manualColumnWidths_) {
            applyColumnWidths();
            return;
        }
        const int available = viewport()->width();
        if (available <= 0 || !header()->count())
            return;

        // Name takes the remaining space. Measuring it would request off-screen icons.
        QList<int> widths{0};
        int otherWidth = 0;
        for (int column = 1; column < header()->count(); ++column) {
            const int contentWidth = column == attrColumn
                ? fontMetrics().horizontalAdvance(attributeSample) + 12 : sizeHintForColumn(column);
            int preferred = qMax(header()->sectionSizeHint(column), contentWidth);
            if (column == static_cast<int>(FilePanel::SortColumn::Modified))
                preferred = qMax(preferred, QFontMetrics(AppFonts::preview()).horizontalAdvance(
                    QStringLiteral("0000-00-00 00:00:00")) + 12);
            widths.append(qMax(header()->minimumSectionSize(), preferred));
            if (!isColumnHidden(column))
                otherWidth += widths.last();
        }
        // Give filenames the remaining space after fitting the metadata columns.
        widths[0] = qMax(header()->minimumSectionSize(), available - otherWidth);
        int totalWidth = 0;
        for (const int width : std::as_const(widths))
            totalWidth += width;
        columnFractions_.clear();
        for (const int width : std::as_const(widths))
            columnFractions_.append(double(width) / totalWidth);
        columnScale_ = visibleColumnScale();
        applyColumnWidths();
    }

    void refreshAutoColumnWidths()
    {
        if (!manualColumnWidths_)
            fitFolderColumns();
    }

    void setDateColumnHidden(bool hidden)
    {
        const QScopedValueRollback guard(applyingColumnWidths_, true);
        if (isColumnHidden(static_cast<int>(FilePanel::SortColumn::Modified)) != hidden) {
            setColumnHidden(static_cast<int>(FilePanel::SortColumn::Modified), hidden);
            columnScale_ = visibleColumnScale();
        }
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == verticalScrollBar() && event->type() == QEvent::Show) {
            // A newly loaded listing can fit before the scrollbar takes its share of the viewport.
            QTimer::singleShot(0, this, &FileTreeView::refreshAutoColumnWidths);
        }
        if (object == window() && (event->type() == QEvent::Resize || event->type() == QEvent::WindowStateChange)
            && updateAttributeVisibility()) {
            // The main window receives its resize before the pane layout settles.
            QTimer::singleShot(0, this, &FileTreeView::fitFolderColumns);
        }
        if (object == header()->viewport()) {
            if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
                headerInteraction_ = static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
            } else if (event->type() == QEvent::MouseButtonRelease) {
                headerInteraction_ = false;
            }
        }
        return QTreeView::eventFilter(object, event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QTreeView::resizeEvent(event);
        if (event->oldSize().width() != event->size().width())
            applyColumnWidths();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        CursorAction direction;
        switch (event->key()) {
        case Qt::Key_Home: direction = MoveHome; break;
        case Qt::Key_End: direction = MoveEnd; break;
        case Qt::Key_PageUp: direction = MovePageUp; break;
        case Qt::Key_PageDown: direction = MovePageDown; break;
        default:
            QTreeView::keyPressEvent(event);
            return;
        }

        const QModelIndex next = moveCursor(direction, event->modifiers());
        if (next.isValid()) {
            selectionModel()->setCurrentIndex(next, QItemSelectionModel::NoUpdate);
            scrollTo(next);
        }
        event->accept();
    }

    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex &index,
                                                         const QEvent *event) const override
    {
        if (event && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
                      || event->type() == QEvent::MouseButtonDblClick || event->type() == QEvent::MouseMove)) {
            const auto *mouse = static_cast<const QMouseEvent *>(event);
            if (!mouse->modifiers().testFlag(Qt::ShiftModifier)) {
                if (event->type() == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton
                    && mouse->modifiers().testFlag(Qt::ControlModifier) && (index.flags() & Qt::ItemIsSelectable))
                    return QItemSelectionModel::Select | QItemSelectionModel::Rows;
                return QItemSelectionModel::NoUpdate;
            }
        }
        return QTreeView::selectionCommand(index, event);
    }

private:
    bool updateAttributeVisibility()
    {
        const bool hidden = window()->width() < 1600 && !window()->isMaximized();
        if (header()->count() <= attrColumn || isColumnHidden(attrColumn) == hidden)
            return false;
        const QScopedValueRollback guard(applyingColumnWidths_, true);
        setColumnHidden(attrColumn, hidden);
        columnScale_ = visibleColumnScale();
        return true;
    }

    double visibleColumnScale() const
    {
        double total = 0.0;
        double visible = 0.0;
        for (int column = 0; column < columnFractions_.size(); ++column) {
            total += columnFractions_[column];
            if (!isColumnHidden(column))
                visible += columnFractions_[column];
        }
        return visible > 0.0 ? total / visible : 1.0;
    }

    void applyColumnWidths()
    {
        if (applyingColumnWidths_ || columnFractions_.isEmpty() || viewport()->width() <= 0)
            return;
        const QScopedValueRollback guard(applyingColumnWidths_, true);
        const double scale = columnScale_ * viewport()->width();
        double cumulative = 0.0;
        int previous = 0;
        for (int column = 0; column < columnFractions_.size(); ++column) {
            if (isColumnHidden(column))
                continue;
            cumulative += columnFractions_[column] * scale;
            const int boundary = qRound(cumulative);
            setColumnWidth(column, qMax(header()->minimumSectionSize(), boundary - previous));
            previous = boundary;
        }
    }

    QList<double> columnFractions_;
    double columnScale_ = 1.0;
    bool manualColumnWidths_ = false;
    bool applyingColumnWidths_ = false;
    bool headerInteraction_ = false;
};

QStringView extensionGroup(QStringView extension)
{
    return extension.startsWith(u"so.") ? extension.first(2) : extension;
}

int compareLibraryVersions(QStringView left, QStringView right)
{
    const auto leftParts = left.split(u'.');
    const auto rightParts = right.split(u'.');
    for (qsizetype i = 1; i < qMin(leftParts.size(), rightParts.size()); ++i) {
        auto a = leftParts[i];
        auto b = rightParts[i];
        while (a.size() > 1 && a.front() == u'0')
            a = a.sliced(1);
        while (b.size() > 1 && b.front() == u'0')
            b = b.sliced(1);
        if (a.size() != b.size())
            return a.size() < b.size() ? -1 : 1;
        const int comparison = a.compare(b);
        if (comparison != 0)
            return comparison;
    }
    if (leftParts.size() != rightParts.size())
        return leftParts.size() < rightParts.size() ? -1 : 1;
    return 0;
}

#ifdef Q_OS_LINUX
QString symbolicLinkSize(const QFileInfo &item)
{
    struct stat metadata {};
    const QByteArray path = QFile::encodeName(item.absoluteFilePath());
    return ::lstat(path.constData(), &metadata) == 0 && S_ISLNK(metadata.st_mode)
        ? formatByteCount(metadata.st_size) : QStringLiteral("?");
}

QIcon symbolicLinkIcon(const QIcon &icon, const QSize &size, qreal devicePixelRatio)
{
    QPixmap pixmap = icon.pixmap(size, devicePixelRatio);
    if (pixmap.isNull())
        return icon;
    const QSizeF logicalSize = pixmap.deviceIndependentSize();
    const qreal badgeSize = qMin(logicalSize.width(), logicalSize.height()) * 0.60;
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(0, logicalSize.height() - badgeSize);
    painter.scale(badgeSize / 12, badgeSize / 12);

    QPainterPath arrow;
    arrow.moveTo(1.0, 11.0);
    arrow.cubicTo(1.0, 6.0, 3.0, 3.9, 6.5, 3.3);
    arrow.lineTo(4.7, 1.5);
    arrow.lineTo(11.0, 1.0);
    arrow.lineTo(10.5, 7.3);
    arrow.lineTo(8.5, 5.4);
    arrow.cubicTo(5.8, 6.1, 4.6, 7.7, 4.6, 11.0);
    arrow.closeSubpath();
    painter.setPen(QPen(Qt::black, 0.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(iconOrange);
    painter.drawPath(arrow);
    painter.end();
    return QIcon(pixmap);
}
#endif

bool matchesSearch(const QModelIndex &index, const QString &prefix)
{
    const QString name = index.siblingAtColumn(0).data(QFileSystemModel::FileNameRole).toString();
    return !prefix.isEmpty() && name != QStringLiteral("..") && name.startsWith(prefix, Qt::CaseInsensitive);
}

class PrefixSearchEdit final : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;

protected:
    void showEvent(QShowEvent *event) override
    {
        QLineEdit::showEvent(event);
        qApp->installEventFilter(this);
    }

    void hideEvent(QHideEvent *event) override
    {
        qApp->removeEventFilter(this);
        QLineEdit::hideEvent(event);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        // Clicks on labels and other non-focusable widgets do not cause FocusOut.
        if (event->type() == QEvent::MouseButtonPress && !QApplication::activePopupWidget()) {
            auto *target = qobject_cast<QWidget *>(object);
            if (target && target != this && !isAncestorOf(target)) {
                hide();
                clear();
            }
        }
        return false;
    }
};

class SearchValidator final : public QValidator
{
public:
    explicit SearchValidator(QTreeView *view) : QValidator(view), view_(view) {}

    State validate(QString &text, int &) const override
    {
        if (text.isEmpty())
            return Acceptable;
        const auto root = view_->rootIndex();
        const auto *model = view_->model();
        const int count = model->rowCount(root);
        for (int row = 0; row < count; ++row)
            if (matchesSearch(model->index(row, 0, root), text))
                return Acceptable;
        return Invalid;
    }

private:
    QTreeView *view_;
};

QColor modifiedColor(const QDateTime &modified, const QColor &background, QTimer &refresh)
{
    const auto now = QDateTime::currentDateTime();
    QDateTime next;
    const auto band = TextColors::modifiedBand(modified, now, &next);
    if (next.isValid()) {
        // One timer per pane, armed for the next visible change.
        const int delay = int(qMin<qint64>(now.msecsTo(next), 86400000));
        if (!refresh.isActive() || delay < refresh.remainingTime())
            refresh.start(delay);
    }
    return TextColors::modifiedPalette(background)[band];
}

class FileSelectionDelegate final : public QStyledItemDelegate
{
public:
    FileSelectionDelegate(FilePanel *panel, QTreeView *view, const QLineEdit *searchEdit)
        : QStyledItemDelegate(view), panel_(panel), view_(view), searchEdit_(searchEdit)
    {
        dateRefresh_.setSingleShot(true);
        dateRefresh_.setTimerType(Qt::PreciseTimer);
        connect(&dateRefresh_, &QTimer::timeout, view, [view] { view->viewport()->update(); });
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        auto *editor = new QLineEdit(parent);
        editor->setAccessibleName(QStringLiteral("New item name"));
        return editor;
    }

    void setEditorData(QWidget *editor, const QModelIndex &index) const override;
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override;

    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const override
    {
        auto span = option;
        const auto ext = index.siblingAtColumn(static_cast<int>(FilePanel::SortColumn::Ext));
        span.rect = option.rect.united(view_->visualRect(ext));
        QStyledItemDelegate::updateEditorGeometry(editor, span, index);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        // Native line edits can be translucent. Avoid showing the extension twice.
        if (index.column() == static_cast<int>(FilePanel::SortColumn::Ext)) {
            if (auto *editor = view_->indexWidget(index.siblingAtColumn(0)); editor && editor->isVisible())
                return;
        }
        const bool marked = option.state.testFlag(QStyle::State_Selected);
        const bool searchCursor = !searchEdit_->isHidden()
            && index.siblingAtColumn(0) == view_->currentIndex().siblingAtColumn(0)
            && matchesSearch(index, searchEdit_->text());
        const bool sizeColumn = index.column() == static_cast<int>(FilePanel::SortColumn::Size);
        const auto column = static_cast<FilePanel::SortColumn>(index.column());
        const bool nameOrExt = column == FilePanel::SortColumn::Name || column == FilePanel::SortColumn::Ext;
        const bool dateColumn = column == FilePanel::SortColumn::Modified;
        const bool executable = nameOrExt && !marked && index.data(ExecutableRole).toBool();
#ifdef Q_OS_LINUX
        const bool linked = index.column() == 0 && index.data(SymbolicLinkRole).toBool();
#else
        const bool linked = false;
#endif
        if (!marked && !searchCursor && !executable && !linked && !sizeColumn && !dateColumn) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
#ifdef Q_OS_LINUX
        if (linked)
            item.icon = symbolicLinkIcon(item.icon, item.decorationSize, view_->devicePixelRatioF());

        item.state.setFlag(QStyle::State_Selected, false);
        if (searchCursor) {
            QColor tint = iconOrange;
            tint.setAlphaF(0.15f);
            item.backgroundBrush = tint;
            item.state.setFlag(QStyle::State_MouseOver, false);
        }
        const auto textRole = QPalette::Text;
        const auto background = item.palette.color(QPalette::Base);
#else
        item.state.setFlag(QStyle::State_Selected, searchCursor);
        const auto textRole = searchCursor ? QPalette::HighlightedText : QPalette::Text;
        if (marked && searchCursor) {
            item.palette.setColor(QPalette::Highlight, item.palette.color(QPalette::AlternateBase));
            item.palette.setColor(textRole, item.palette.color(QPalette::Text));
        }
        const auto background = item.palette.color(searchCursor ? QPalette::Highlight : QPalette::Base);
#endif
        if (dateColumn && !item.text.isEmpty()) {
            const auto modified = index.data(ModifiedRole).toDateTime();
            if (modified.isValid())
                item.palette.setColor(textRole, modifiedColor(modified, background, dateRefresh_));
        } else if (marked && nameOrExt) {
            item.palette.setColor(textRole, iconOrange);
        } else if (executable) {
            const bool dark = background.lightness() < 128;
            item.palette.setColor(textRole, QColor(dark ? "#79D98A" : "#176A32"));
        }
        QStyle *style = item.widget ? item.widget->style() : QApplication::style();
        if (sizeColumn && !item.text.isEmpty() && item.text.front() != u'<') {
            const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, &item, item.widget) + 1;
            const QRect rect = style->subElementRect(QStyle::SE_ItemViewItemText, &item, item.widget)
                                   .adjusted(margin, 0, -margin, 0);
            const QString text = item.text;
            item.text.clear();
            style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);
            const auto visible = item.fontMetrics.elidedText(text, item.textElideMode, rect.width());
            if (visible.isEmpty())
                return;
            QTextLayout layout(visible, item.font, painter->device());
            layout.setFormats(byteFormats(text, background));
            layout.beginLayout();
            auto line = layout.createLine();
            line.setLineWidth(rect.width());
            layout.endLayout();
            painter->save();
            painter->setClipRect(rect, Qt::IntersectClip);
            painter->setPen(item.palette.color(textRole));
            layout.draw(painter, QPointF(rect.x() + rect.width() - line.naturalTextWidth(),
                                          rect.y() + (rect.height() - line.height()) / 2));
            painter->restore();
            return;
        }
        style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);
#ifndef Q_OS_LINUX
        if (searchCursor && index.column() == 0)
            painter->fillRect(QRect(item.rect.topLeft(), QSize(2, item.rect.height())), item.palette.accent());
#endif
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::FocusIn) {
            auto *editor = static_cast<QLineEdit *>(object);
            const QVariant selectionEnd = editor->property("initialSelectionEnd");
            if (selectionEnd.isValid()) {
                // The view selects all text before focusing the editor.
                editor->setSelection(0, selectionEnd.toInt());
                editor->setProperty("initialSelectionEnd", {});
            }
        }
        if (event->type() == QEvent::ShortcutOverride) {
            auto *key = static_cast<QKeyEvent *>(event);
            if ((key->modifiers() & Qt::ControlModifier)
                && (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right)) {
                key->accept();
                return true;
            }
        }
        if (event->type() == QEvent::FocusOut) {
            if (static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason)
                emit closeEditor(static_cast<QWidget *>(object), RevertModelCache);
            return false;
        }
        return QStyledItemDelegate::eventFilter(object, event);
    }

private:
    FilePanel *panel_;
    QTreeView *view_;
    const QLineEdit *searchEdit_;
    mutable QTimer dateRefresh_;
};

bool hasParent(const QString &path)
{
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    if (path.startsWith(QStringLiteral("//")))
        return path.size() > 2;
#endif
    return !QDir(path).isRoot();
}

QString parentPath(const QString &path)
{
    if (isNetworkContainer(path))
        return QStringLiteral("//");
#ifdef Q_OS_LINUX
    // A GVfs folder name holds connection details. Its parent is the virtual server folder.
    if (const auto share = LinuxNetwork::shareForPath(path); share.desktop && share.path == path)
        return QStringLiteral("//") + share.server;
#endif
    QString parent = path.left(path.lastIndexOf(u'/'));
    if (parent.isEmpty() || parent.endsWith(u':'))
        parent += u'/';
    return parent;
}

// The name that identifies a folder in its parent listing.
QString childName(const QString &path)
{
#ifdef Q_OS_LINUX
    if (const auto share = LinuxNetwork::shareForPath(path); share.desktop && share.path == path)
        return share.share;
#endif
    return path.section(u'/', -1);
}

QString linkTarget(const QFileInfo &item)
{
    if (item.isJunction())
        return item.junctionTarget();
    if (item.isSymLink())
        return item.symLinkTarget();
    return item.absoluteFilePath();
}

DirectorySnapshot readDirectory(const QString &requested, const CancellationCheck &canceled)
{
    QString path = requested;
#ifdef Q_OS_LINUX
    if (path.startsWith(QStringLiteral("//")) && path.size() > 2) {
        const QString server = path.section(u'/', 2, 2);
        const QString share = path.section(u'/', 3, 3);
        const auto access = share.isEmpty() ? LinuxNetwork::listShares(server, canceled)
                                            : LinuxNetwork::openShare(server, share, canceled);
        if (share.isEmpty() || !access.error.isEmpty()) {
            DirectorySnapshot listing{access.path, {}, true, access.error, access.names};
            if (access.loginRequired)
                listing.loginAddress = path.section(u'/', 2, 3);
            return listing;
        }
        path = QDir::cleanPath(access.path + u'/' + path.section(u'/', 4));
    }
#endif
    if (listsInOneRequest(path)) {
        DirectorySnapshot listing{QDir::cleanPath(path), {}, true};
        ShareFolder folder;
#ifdef Q_OS_LINUX
        // The share may have disconnected since this folder was last open. Its old entry can linger for a moment.
        const auto share = LinuxNetwork::shareForPath(listing.path);
        for (int attempt = 0; attempt < 30 && !canceled(); ++attempt) {
            if (attempt)
                QThread::msleep(100);
            if (!LinuxNetwork::isMounted(share)) {
                const auto access = LinuxNetwork::openShare(share.server, share.share, canceled);
                if (access.loginRequired)
                    return {{}, {}, true, access.error, {}, {}, share.server + u'/' + share.share};
                if (!access.error.isEmpty()) {
                    folder = {{}, access.error, false};
                    break;
                }
                listing.path = access.path + QDir::cleanPath(path).mid(share.path.size());
            }
            folder = readShareFolder(listing.path, canceled);
            if (!folder.disconnected)
                break;
        }
#endif
        listing.error = folder.error;
        if (!folder.accessible)
            listing.path.clear();
        const bool skipUnwanted = skipUnwantedSystemFilesEnabled();
        for (const auto &entry : folder.entries) {
            if (!folder.error.isEmpty())
                break;
            if (skipUnwanted && isUnwantedSystemEntry(entry.name))
                continue;
            listing.items.append(QFileInfo(listing.path + u'/' + entry.name));
            listing.attributes.append(entry.details.attributes);
            listing.details.append(entry.details);
        }
        return listing;
    }
    if (isNetworkContainer(path)) {
        DirectorySnapshot listing{path, {}, true};
        listing.networkNames = networkChildren(path, canceled, listing.error);
        return listing;
    }
    const QFileInfo entry(path);
    const QFileInfo folder(linkTarget(entry));
    const QString canonical = entry.isJunction() || entry.isSymLink() ? folder.canonicalFilePath() : QString();
    DirectorySnapshot listing{QDir::cleanPath(canonical.isEmpty() ? folder.absoluteFilePath() : canonical), {}};
    listing.network = isNetworkPath(listing.path);
    std::error_code error;
    std::filesystem::directory_iterator child(folder.filesystemAbsoluteFilePath(), error), end;
    const bool skipUnwanted = skipUnwantedSystemFilesEnabled();
    // QFileInfo::isReadable and QFileSystemModel do not reliably report Windows directory-listing access errors.
    // Probe enumeration on local drives too, and keep the live model for folders that can be read.
    for (; listing.network && !error && child != end && !canceled(); child.increment(error)) {
        QFileInfo info(child->path());
        if (skipUnwanted && isUnwantedSystemEntry(info.fileName()))
            continue;
        info.stat();
        listing.items.append(info);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        listing.attributes.append(fileAttributeText(info.absoluteFilePath()));
#endif
    }
    if (error) {
        if (!folder.isDir())
            listing.path.clear();
        listing.items.clear();
        listing.error = QString::fromLocal8Bit(error.message());
    }
    return listing;
}

}

// Prefer details that came with the listing. QFileInfo asks the server about each file.
class RowInfo : public FolderItem
{
public:
    explicit RowInfo(const QModelIndex &name, const QFileInfo &item)
        : FolderItem(item, name.data(DetailsRole).isValid()
                               ? std::optional(name.data(DetailsRole).value<ItemDetails>()) : std::nullopt) {}

    bool isFolder() const { return FolderItem::isFolder() || (!details() && info().isJunction()); }
    bool isExecutable() const { return details() ? details()->executable : executableFile(info()); }
};

class PanelFileModel final : public QSortFilterProxyModel
{
public:
    explicit PanelFileModel(QTreeView *view)
        : QSortFilterProxyModel(view)
#ifdef Q_OS_WIN
        , icons_(view)
#endif
    {
        names_.setCaseSensitivity(Qt::CaseInsensitive);
        names_.setNumericMode(true);
#ifdef Q_OS_WIN
        connect(this, &QAbstractItemModel::modelAboutToBeReset, this, [this] { icons_.reset(); });
#endif
    }

    void setRowsVisible(bool visible)
    {
        beginFilterChange();
        rowsVisible_ = visible;
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    void setFolder(QAbstractItemModel *source, const QModelIndex &folder, bool showParent, bool clearSizes = true)
    {
        if (sourceModel() != source)
            setSourceModel(source);
        beginFilterChange();
        folder_ = folder;
        if (clearSizes)
            sizes_.clear();
        showParent_ = showParent;
        skipUnwantedSystemFiles_ = skipUnwantedSystemFilesEnabled();
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    QFileInfo fileInfo(const QModelIndex &index) const
    {
        return sourceFileInfo(mapToSource(index));
    }

    RowInfo rowInfo(const QModelIndex &index) const { return sourceRowInfo(mapToSource(index)); }

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override
    {
        if (orientation == Qt::Horizontal && role == Qt::InitialSortOrderRole)
            return initialSortOrder(static_cast<FilePanel::SortColumn>(section));
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
            if (section == attrColumn)
                return QStringLiteral("Attr");
            if (section == static_cast<int>(FilePanel::SortColumn::Ext))
                return QStringLiteral("Ext");
            if (section == static_cast<int>(FilePanel::SortColumn::Size))
                return QStringLiteral("Size");
        }
        return QSortFilterProxyModel::headerData(section, orientation, role);
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override
    {
#ifdef Q_OS_WIN
        if (role == Qt::DecorationRole && index.isValid() && index.column() == 0
            && qobject_cast<QFileSystemModel *>(sourceModel())
            && index.data(QFileSystemModel::FileNameRole).toString() != u"..") {
            const auto icon = icons_.icon(index);
            if (!icon.isNull())
                return icon;
        }
#endif
        if (index.isValid() && index.column() == attrColumn && role == Qt::DisplayRole)
            return attributes(mapToSource(index));
        if (role == Qt::FontRole && (index.column() == static_cast<int>(FilePanel::SortColumn::Size)
                                    || index.column() == static_cast<int>(FilePanel::SortColumn::Modified)))
            return fixedFont_;
        if (index.isValid() && role == Qt::TextAlignmentRole) {
            if (index.column() == static_cast<int>(FilePanel::SortColumn::Ext))
                return int(Qt::AlignLeft | Qt::AlignVCenter);
            if (index.column() == static_cast<int>(FilePanel::SortColumn::Size))
                return int(Qt::AlignRight | Qt::AlignVCenter);
        }
        if (index.isValid() && role == ModifiedRole)
            return rowInfo(index).modified();
        if (index.isValid() && role == ExecutableRole) {
            const auto nameIndex = index.siblingAtColumn(0);
            const auto virtualFolder = nameIndex.data(VirtualFolderRole);
            if (virtualFolder.isValid()) {
#ifdef Q_OS_WIN
                return !virtualFolder.toBool() && executableName(nameIndex.data(QFileSystemModel::FileNameRole).toString());
#else
                return false;
#endif
            }
            return rowInfo(index).isExecutable();
        }
#ifdef Q_OS_LINUX
        if (index.isValid() && role == SymbolicLinkRole)
            return !index.siblingAtColumn(0).data(VirtualFolderRole).isValid() && rowInfo(index).isLink();
#endif
        if (role != Qt::DisplayRole || !index.isValid())
            return QSortFilterProxyModel::data(index, role);

        const QModelIndex nameIndex = index.siblingAtColumn(0);
        const QString name = nameIndex.data(QFileSystemModel::FileNameRole).toString();
        const QVariant virtualFolder = nameIndex.data(VirtualFolderRole);
        const RowInfo item = rowInfo(index);
        const bool folder = name == QStringLiteral("..")
            || (virtualFolder.isValid() ? virtualFolder.toBool() : item.isFolder());
        const QStringView extension = folder ? QStringView() : fileExtension(name);
        if (index.column() == static_cast<int>(FilePanel::SortColumn::Name)) {
            if (folder)
                return QStringLiteral("[%1]").arg(name);
            if (!extension.isEmpty())
                return name.left(name.size() - extension.size() - 1);
        }
        if (index.column() == static_cast<int>(FilePanel::SortColumn::Ext))
            return extension.toString();
        if (virtualFolder.isValid()) {
            if (index.column() == static_cast<int>(FilePanel::SortColumn::Size) && folder)
                return QStringLiteral("<DIR>");
            return QSortFilterProxyModel::data(index, role);
        }
        if (index.column() == static_cast<int>(FilePanel::SortColumn::Modified))
            return item.modified().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (index.column() == static_cast<int>(FilePanel::SortColumn::Size)) {
            const auto size = sizes_.constFind(nameIndex.data(QFileSystemModel::FilePathRole).toString());
            QString formatted;
            if (size != sizes_.cend()) {
                formatted = *size ? formatByteCount((*size)->bytes) : QStringLiteral("?");
                if (*size && (*size)->incomplete)
                    formatted.prepend(u'≥');
            } else if (folder) {
                formatted = QStringLiteral("<DIR>");
            } else if (item.isFile()) {
                formatted = formatByteCount(item.size());
            }
#ifdef Q_OS_LINUX
            if (item.isLink()) {
                const QString linkSize = symbolicLinkSize(item.info());
                if (name.startsWith(u"lib") && extensionGroup(extension) == u"so")
                    return linkSize;
                return QStringLiteral("%1 (%2)").arg(linkSize, formatted.isEmpty() ? QStringLiteral("?") : formatted);
            }
#endif
            if (!formatted.isEmpty())
                return formatted;
        }
        return QSortFilterProxyModel::data(index, role);
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        auto result = QSortFilterProxyModel::flags(index);
        if (index.siblingAtColumn(0).data(ReadFailureRole).isValid()
            || index.siblingAtColumn(0).data(NetworkTargetRole).isValid()
            || index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
            result &= ~(Qt::ItemIsSelectable | Qt::ItemIsEditable);
        else if (index.isValid() && index.column() == static_cast<int>(FilePanel::SortColumn::Name))
            result |= Qt::ItemIsEditable;
        else
            result &= ~Qt::ItemIsEditable;
        return result;
    }

    bool hasFolderSize(const QString &path) const { return sizes_.contains(path); }
    std::optional<DirectoryStats> folderSize(const QString &path) const { return sizes_.value(path); }

    void beginFolderSizes(const QQueue<QString> &paths, const QModelIndex &root, int lastRow)
    {
        sizes_.clear();
        for (const auto &path : paths)
            sizes_.insert(path, std::nullopt);
        const int column = static_cast<int>(FilePanel::SortColumn::Size);
        emit dataChanged(index(0, column, root), index(lastRow, column, root), {Qt::DisplayRole});
    }

    void renameFolderSizes(const RenamedItems &renamed)
    {
        const auto previous = std::move(sizes_);
        for (auto it = previous.cbegin(); it != previous.cend(); ++it)
            sizes_.insert(renamed.updatedPath(it.key()), it.value());
    }

    void setFolderSize(const QString &path, std::optional<DirectoryStats> stats)
    {
        sizes_.insert(path, stats);
        notifyFolderSizeChanged(path);
    }

    void forgetFolderSize(const QString &path)
    {
        sizes_.remove(path);
        notifyFolderSizeChanged(path);
    }

private:
    QString attributes(const QModelIndex &index) const
    {
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        const auto name = index.siblingAtColumn(0);
        if (name.data(QFileSystemModel::FileNameRole).toString() == u".."
            || name.data(VirtualFolderRole).isValid() || name.data(ReadFailureRole).isValid())
            return {};
        const auto stored = name.data(AttributesRole);
        if (stored.isValid())
            return stored.toString();
        const auto path = name.data(QFileSystemModel::FilePathRole).toString();
        if (!path.isEmpty())
            return fileAttributeText(path);
#else
        Q_UNUSED(index);
#endif
        return {};
    }

    QFileInfo sourceFileInfo(const QModelIndex &index) const
    {
        const QModelIndex name = index.siblingAtColumn(0);
        const auto *files = qobject_cast<const QFileSystemModel *>(sourceModel());
        return files ? files->fileInfo(name) : name.data(FileInfoRole).value<QFileInfo>();
    }

    RowInfo sourceRowInfo(const QModelIndex &index) const
    {
        return RowInfo(index.siblingAtColumn(0), sourceFileInfo(index));
    }

    void notifyFolderSizeChanged(const QString &path)
    {
        for (int row = 0; row < rowCount(mapFromSource(folder_)); ++row) {
            const QModelIndex item = index(row, 0, mapFromSource(folder_));
            if (item.data(QFileSystemModel::FilePathRole).toString() == path) {
                const QModelIndex sizeIndex = item.siblingAtColumn(static_cast<int>(FilePanel::SortColumn::Size));
                emit dataChanged(sizeIndex, sizeIndex, {Qt::DisplayRole});
                break;
            }
        }
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (skipUnwantedSystemFiles_
            && isUnwantedSystemEntry(sourceModel()->index(row, 0, parent).data(QFileSystemModel::FileNameRole).toString()))
            return false;
        if (parent != folder_)
            return true;
        if (!rowsVisible_)
            return false;
        const QString name = sourceModel()->index(row, 0, parent).data(QFileSystemModel::FileNameRole).toString();
        if (name == QStringLiteral(".."))
            return showParent_;
        return true;
    }

    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
    {
        const QModelIndex leftNameIndex = left.siblingAtColumn(0);
        const QModelIndex rightNameIndex = right.siblingAtColumn(0);
        const QString leftName = leftNameIndex.data(QFileSystemModel::FileNameRole).toString();
        const QString rightName = rightNameIndex.data(QFileSystemModel::FileNameRole).toString();
        const bool leftIsParent = leftName == QStringLiteral("..");
        const bool rightIsParent = rightName == QStringLiteral("..");
        // Qt swaps the comparison operands when sorting in descending order.
        const bool ascending = sortOrder() == Qt::AscendingOrder;
        if (leftIsParent != rightIsParent)
            return ascending ? leftIsParent : rightIsParent;

        const RowInfo leftInfo = sourceRowInfo(leftNameIndex);
        const RowInfo rightInfo = sourceRowInfo(rightNameIndex);
        const bool virtualRows = leftNameIndex.data(VirtualFolderRole).isValid();
        const bool leftIsFolder = virtualRows ? leftNameIndex.data(VirtualFolderRole).toBool() : leftInfo.isFolder();
        const bool rightIsFolder = virtualRows ? rightNameIndex.data(VirtualFolderRole).toBool() : rightInfo.isFolder();
        if (leftIsFolder != rightIsFolder)
            return ascending ? leftIsFolder : rightIsFolder;
        if (leftIsFolder) {
            const int comparison = names_.compare(leftName, rightName);
            return ascending ? comparison < 0 : comparison > 0;
        }

        switch (static_cast<FilePanel::SortColumn>(left.column())) {
        case FilePanel::SortColumn::Size:
            if (virtualRows) {
                const auto a = leftNameIndex.data(ArchiveSizeRole).toLongLong();
                const auto b = rightNameIndex.data(ArchiveSizeRole).toLongLong();
                if (a != b)
                    return a < b;
                break;
            }
            if (leftInfo.size() != rightInfo.size())
                return leftInfo.size() < rightInfo.size();
            break;
        case FilePanel::SortColumn::Ext: {
            const QStringView leftExt = fileExtension(leftName);
            const QStringView rightExt = fileExtension(rightName);
            const int comparison = names_.compare(extensionGroup(leftExt), extensionGroup(rightExt));
            if (comparison != 0)
                return comparison < 0;
            if (extensionGroup(leftExt).compare(u"so", Qt::CaseInsensitive) == 0) {
                const auto leftBase = QStringView(leftName).chopped(leftExt.size() + 1);
                const auto rightBase = QStringView(rightName).chopped(rightExt.size() + 1);
                const int baseComparison = names_.compare(leftBase, rightBase);
                if (baseComparison != 0)
                    return baseComparison < 0;
                const int versionComparison = compareLibraryVersions(leftExt, rightExt);
                if (versionComparison != 0)
                    return versionComparison < 0;
            }
            break;
        }
        case FilePanel::SortColumn::Modified:
            if (!virtualRows && leftInfo.modified() != rightInfo.modified())
                return leftInfo.modified() < rightInfo.modified();
            break;
        case FilePanel::SortColumn::Attributes: {
            const int order = attributes(leftNameIndex).compare(attributes(rightNameIndex));
            if (order)
                return order < 0;
            break;
        }
        case FilePanel::SortColumn::Name:
            break;
        }
        return names_.compare(leftName, rightName) < 0;
    }

private:
    QHash<QString, std::optional<DirectoryStats>> sizes_;
    QPersistentModelIndex folder_;
    bool showParent_ = false;
    bool rowsVisible_ = true;
    bool skipUnwantedSystemFiles_ = true;
    const QFont fixedFont_ = AppFonts::preview();
#ifdef Q_OS_WIN
    mutable WindowsFileIcons icons_;
#endif
    QCollator names_;
};

void FileSelectionDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *line = static_cast<QLineEdit *>(editor);
    const QString name = index.data(QFileSystemModel::FileNameRole).toString();
    const QFileInfo item = static_cast<const PanelFileModel *>(index.model())->fileInfo(index);
    const qsizetype selectionEnd = renameSelectionLength(item, name);
    line->setText(name);
    line->setProperty("initialSelectionEnd", selectionEnd);
}

void FileSelectionDelegate::setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const
{
    const QFileInfo item = static_cast<const PanelFileModel *>(index.model())->fileInfo(index);
    const QString name = static_cast<QLineEdit *>(editor)->text();
    QMetaObject::invokeMethod(panel_, [panel = panel_, item, name] {
        emit panel->renameRequested(item, name);
    }, Qt::QueuedConnection);
}

FilePanel::FilePanel(const QString &name, QWidget *parent)
    : QWidget(parent),
      pathLabel_(new PathLabel(this)),
      pathEdit_(new QLineEdit(this)),
      pathStack_(new QStackedWidget(this)),
      pathRow_(new QFrame(this)),
      searchEdit_(new PrefixSearchEdit(this)),
      driveBar_(new DriveBar(this)),
      view_(new FileTreeView(this)),
      selectionSummary_(new ByteCountLabel(this)),
      watchTimer_(new QTimer(this)),
      networkModel_(new QStandardItemModel(this)),
      filteredModel_(new PanelFileModel(view_)),
      folderSizeWatcher_(new QFutureWatcher<DirectoryStats>(this))
{
    watchTimer_->setSingleShot(true);
    connect(watchTimer_, &QTimer::timeout, this, &FilePanel::updateWatchedDirectory);
    pathEdit_->setAccessibleName(QStringLiteral("%1 directory path").arg(name));
    pathEdit_->setFrame(false);
    pathEdit_->setTextMargins(3, 0, 0, 0);
    pathLabel_->setAccessibleName(QStringLiteral("%1 current path").arg(name));
    pathLabel_->setTextFormat(Qt::PlainText);
    pathLabel_->setContentsMargins(3, 1, 0, 1);
    pathLabel_->setAttribute(Qt::WA_StyledBackground);
    pathLabel_->setCursor(Qt::PointingHandCursor);
    pathLabel_->setFocusPolicy(Qt::StrongFocus);
    pathLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pathLabel_->installEventFilter(this);
    pathEdit_->installEventFilter(this);
    pathStack_->addWidget(pathLabel_);
    pathStack_->addWidget(pathEdit_);
    view_->setAccessibleName(name);
    const QFont headerFont = view_->header()->font();
    view_->setFont(AppFonts::fileList(view_->font()));
    view_->header()->setFont(headerFont);
    selectionSummary_->setAccessibleName(QStringLiteral("%1 selection total").arg(name));
    selectionSummary_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    selectionSummary_->setObjectName(QStringLiteral("paneTotals"));
    selectionSummary_->setWordWrap(true);
    selectionSummary_->setToolTip(QStringLiteral("Selected / total. Bytes include files and measured folders."));
    selectionSummary_->setMinimumHeight(selectionSummary_->fontMetrics().height());
    searchEdit_->setAccessibleName(QStringLiteral("%1 file search").arg(name));
    searchEdit_->setPlaceholderText(QStringLiteral("Find files and folders by name"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->hide();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);
    layout->addWidget(driveBar_);
    connect(driveBar_, &DriveBar::driveRequested, this, &FilePanel::driveRequested);
#ifdef Q_OS_LINUX
    connect(driveBar_, &DriveBar::homeRequested, this, [this] {
        if (openDirectory(QDir::homePath()))
            focusList();
    });
#endif
    pathRow_->setObjectName(QStringLiteral("panePathRow"));
    pathRow_->setFrameStyle(view_->frameStyle());
    pathRow_->setLineWidth(view_->lineWidth());
    auto *pathRow = new QHBoxLayout(pathRow_);
    pathRow->setContentsMargins(0, 0, 0, 0);
    pathRow->setSpacing(0);
    pathRow->addWidget(pathStack_, 1);
    auto *capacity = new QLabel(pathRow_);
    capacity->setAccessibleName(QStringLiteral("Available and total space"));
    capacity->setContentsMargins(4, 1, 3, 1);
    capacity->setAttribute(Qt::WA_StyledBackground);
    pathRow->addWidget(capacity);
    layout->addWidget(pathRow_);
    installPaneIntegration(this, view_, capacity);
    layout->addWidget(view_, 1);
    layout->addWidget(searchEdit_);
    layout->addWidget(selectionSummary_);
    resultPath_ = new QLabel(this);
    resultPath_->setAccessibleName(QStringLiteral("Current result path"));
    resultPath_->setTextFormat(Qt::PlainText);
    resultPath_->setWordWrap(true);
    resultPath_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    resultPath_->hide();
    layout->addWidget(resultPath_);
    connect(this, &FilePanel::currentItemChanged, this, [this] {
        if (temporaryView() && !inArchive())
            resultPath_->setText(QDir::toNativeSeparators(currentItem().absoluteFilePath()));
    });

    networkModel_->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Ext"), QStringLiteral("Size"), QStringLiteral("Date Modified")});
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    networkModel_->setColumnCount(attrColumn + 1);
#endif
    filteredModel_->setFolder(networkModel_, {}, false);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setModel(filteredModel_);
    view_->setItemDelegate(new FileSelectionDelegate(this, view_, searchEdit_));
    view_->installEventFilter(this);
    view_->viewport()->installEventFilter(this);
    searchEdit_->installEventFilter(this);
    view_->setRootIsDecorated(false);
    view_->setItemsExpandable(false);
    view_->setUniformRowHeights(true);
    view_->setAllColumnsShowFocus(true);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSortingEnabled(true);
    view_->sortByColumn(static_cast<int>(SortColumn::Ext), Qt::AscendingOrder);
    static_cast<FileTreeView *>(view_)->configureColumnSizing();

    connect(pathEdit_, &QLineEdit::returnPressed, this, [this] {
        if (openDirectory(pathEdit_->text()))
            focusList();
    });
    connect(view_, &QTreeView::activated, this, &FilePanel::openItem);
    searchEdit_->setValidator(new SearchValidator(view_));
    connect(searchEdit_, &QLineEdit::textChanged, this, [this] { selectSearchMatch(); });
    connect(searchEdit_, &QLineEdit::returnPressed, this, [this] {
        const QModelIndex match = view_->currentIndex();
        if (!matchesSearch(match, searchEdit_->text()))
            return;
        closeSearch();
        focusList();
        openItem(match);
    });
    connect(filteredModel_, &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex &parent) {
        if (parent != view_->rootIndex())
            return;
        if (!searchEdit_->text().isEmpty() && !matchesSearch(view_->currentIndex(), searchEdit_->text()))
            selectSearchMatch();
    });
    connect(filteredModel_, &QAbstractItemModel::rowsInserted, this, &FilePanel::scheduleListingUpdate);
    connect(filteredModel_, &QAbstractItemModel::rowsRemoved, this, &FilePanel::scheduleListingUpdate);
    connect(filteredModel_, &QAbstractItemModel::modelReset, this, &FilePanel::scheduleListingUpdate);
    connect(filteredModel_, &QAbstractItemModel::dataChanged, this, &FilePanel::scheduleListingUpdate);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::selectionChanged);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::updateSelectionSummary);
    connect(view_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, &FilePanel::currentItemChanged);
    connect(folderSizeWatcher_, &QFutureWatcher<DirectoryStats>::finished, this, [this] {
        if (runningFolderValid_) {
            if (!folderSizeWatcher_->isCanceled() && folderSizeWatcher_->future().resultCount() != 0) {
                const auto stats = folderSizeWatcher_->result();
                if (stats.externalLinks && detectingLinks_ && includeExternalSizes(this, runningFolder_)
                    && runningFolderValid_) {
                    scanRunningFolder(ScanLinks::FollowExternal);
                    return;
                }
                if (runningFolderValid_) {
                    filteredModel_->setFolderSize(runningFolder_, stats);
                }
            } else {
                filteredModel_->forgetFolderSize(runningFolder_);
            }
            updateSelectionSummary();
        }
        runningFolder_.clear();
        startFolderSize();
    });
    updateSelectionSummary();
    openDirectory(QDir::homePath());
}

FilePanel::~FilePanel()
{
    if (directoryListing_)
        directoryListing_->cancel();
    if (directoryProgress_)
        delete directoryProgress_.data();
    folderSizeWatcher_->cancel();
}

bool FilePanel::eventFilter(QObject *object, QEvent *event)
{
    if (object == pathLabel_ && event->type() == QEvent::MouseButtonRelease
        && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
        editPath();
        return true;
    }
    if (object == searchEdit_ && event->type() == QEvent::FocusOut
        && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason && !searchEdit_->isHidden())
        closeSearch();
    if (object == pathEdit_ && event->type() == QEvent::FocusOut
        && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason
        && pathStack_->currentWidget() == pathEdit_) {
        pathStack_->setCurrentWidget(pathLabel_);
    }
    if (event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (object == view_ && key->modifiers() == Qt::AltModifier
            && (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right)) {
            stepHistory(key->key() == Qt::Key_Left ? -1 : 1);
            return true;
        }
        if (object == view_ && key->key() == Qt::Key_Backspace && key->modifiers() == Qt::NoModifier) {
            goUp();
            return true;
        }
        if (object == view_ && temporaryView() && key->key() == Qt::Key_Escape) {
            leaveTemporary();
            return true;
        }
        if (object == view_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && (key->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier) {
            emit insertNameRequested();
            return true;
        }
        if (object == view_ && handleSelectionKey(key))
            return true;
        if (object == pathLabel_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Space)) {
            editPath();
            return true;
        }
        if (object == pathEdit_ && key->key() == Qt::Key_Escape) {
            pathStack_->setCurrentWidget(pathLabel_);
            focusList();
            return true;
        }
        if (object == view_ || object == searchEdit_) {
            QString text = key->text();
            const auto modifiers = key->modifiers();
            const bool alt = modifiers == Qt::AltModifier
                || modifiers == (Qt::AltModifier | Qt::ShiftModifier);
            if (alt && (text.isEmpty() || !text.front().isPrint()) && key->key() <= 0xffff) {
                const QChar character(static_cast<char16_t>(key->key()));
                text = modifiers.testFlag(Qt::ShiftModifier) ? character : character.toLower();
            }
            if (!text.isEmpty() && text.front().isPrint() && !text.front().isSpace()) {
                if (alt) {
                    searchEdit_->show();
                    searchEdit_->setFocus();
                    searchEdit_->insert(text);
                    return true;
                }
                if (object == view_ && !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                    emit commandTextEntered(text);
                    return true;
                }
            }
        }
        if (object == searchEdit_) {
            if (key->key() == Qt::Key_Escape) {
                closeSearch();
                focusList();
                return true;
            }
            const bool arrow = key->key() == Qt::Key_Up || key->key() == Qt::Key_Down;
            const bool insert = key->key() == Qt::Key_Insert && key->modifiers() == Qt::NoModifier;
            if (arrow || insert) {
                const auto current = view_->currentIndex();
                if ((insert || key->modifiers() == Qt::ShiftModifier)
                    && matchesSearch(current, searchEdit_->text()) && !currentItem().filePath().isEmpty())
                    view_->selectionModel()->select(current, QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
                selectSearchMatch(key->key() == Qt::Key_Up ? -1 : 1);
                return true;
            }
        }
    }
    return QWidget::eventFilter(object, event);
}

bool FilePanel::handleSelectionKey(const QKeyEvent *key)
{
    for (const auto action : {QKeySequence::Copy, QKeySequence::Cut, QKeySequence::Paste}) {
        if (key->matches(action)) {
            emit clipboardRequested(action);
            return true;
        }
    }
    if (key->modifiers() == Qt::KeypadModifier
        && (key->key() == Qt::Key_Plus || key->key() == Qt::Key_Minus || key->key() == Qt::Key_Asterisk)) {
        selectByMask(key->key());
        return true;
    }
    const bool up = key->key() == Qt::Key_Up;
    const bool down = key->key() == Qt::Key_Down;
    const bool shiftArrow = (up || down) && key->modifiers() == Qt::ShiftModifier;
    if (!shiftArrow && key->modifiers() != Qt::NoModifier)
        return false;

    if (key->key() == Qt::Key_Delete) {
        emit trashRequested();
        return true;
    }
    const bool insert = key->key() == Qt::Key_Insert;
    const bool space = key->key() == Qt::Key_Space;
    if (!insert && !space && !up && !down)
        return false;
    auto *selection = view_->selectionModel();
    const QModelIndex current = view_->currentIndex();
    if (!current.isValid())
        return false;

    if (insert || space || shiftArrow) {
        const QFileInfo item = currentItem();
        if (!item.filePath().isEmpty()) {
            const bool countFolder = !inArchive() && space && (item.isDir() || item.isJunction());
            selection->select(current, QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
            if (countFolder && selection->isSelected(current))
                queueFolderSize(item);
            else if (countFolder) {
                const auto path = item.absoluteFilePath();
                if (pendingFolders_.removeAll(path))
                    filteredModel_->forgetFolderSize(path);
                if (runningFolder_ == path) {
                    runningFolderValid_ = false;
                    folderSizeWatcher_->cancel();
                    filteredModel_->forgetFolderSize(path);
                }
            }
        }
    }
    if (insert || up || down) {
        const QModelIndex next = filteredModel_->index(current.row() + (up ? -1 : 1), 0, view_->rootIndex());
        if (next.isValid()) {
            selection->setCurrentIndex(next, QItemSelectionModel::NoUpdate);
            view_->scrollTo(next);
        }
    }
    return true;
}

void FilePanel::selectByMask(int key)
{
    const bool invert = key == Qt::Key_Asterisk;
    const bool select = key == Qt::Key_Plus;
    QString mask = QStringLiteral("*");
    if (!invert) {
        mask = QInputDialog::getText(this, select ? QStringLiteral("Select items") : QStringLiteral("Deselect items"),
                                     QStringLiteral("Name mask"), QLineEdit::Normal, mask);
        if (mask.isEmpty())
            return;
    }
    const auto pattern = QRegularExpression::fromWildcard(mask, Qt::CaseInsensitive);
    QItemSelection rows;
    for (int i = 0; i < filteredModel_->rowCount(view_->rootIndex()); ++i) {
        const auto index = filteredModel_->index(i, 0, view_->rootIndex());
        if (!(index.flags() & Qt::ItemIsSelectable))
            continue;
        if (invert && (inArchive() ? index.data(VirtualFolderRole).toBool()
                                   : !filteredModel_->rowInfo(index).isFile()))
            continue;
        if (pattern.match(index.data(QFileSystemModel::FileNameRole).toString()).hasMatch())
            rows.select(index, index);
    }
    const auto mode = invert ? QItemSelectionModel::Toggle
                             : select ? QItemSelectionModel::Select : QItemSelectionModel::Deselect;
    view_->selectionModel()->select(rows, mode | QItemSelectionModel::Rows);
}

void FilePanel::scanFolderSizes()
{
    if ((!fileSystemView() && !resultView()) || directory_.isEmpty())
        return;

    const auto root = view_->rootIndex();
    const int count = filteredModel_->rowCount(root);
    const int cursor = view_->currentIndex().row();
    QQueue<QString> folders;
    qsizetype start = 0;
    int lastRow = -1;
    for (int row = 0; row < count; ++row) {
        const auto index = filteredModel_->index(row, 0, root);
        if (!(index.flags() & Qt::ItemIsSelectable))
            continue;
        const auto item = filteredModel_->fileInfo(index);
        if (!filteredModel_->rowInfo(index).isFolder())
            break; // Folders always precede files.
        if (row == cursor)
            start = folders.size();
        folders.enqueue(item.absoluteFilePath());
        lastRow = row;
    }
    if (folders.isEmpty())
        return;

    std::rotate(folders.begin(), folders.begin() + start, folders.end());
    pendingFolders_ = std::move(folders);
    filteredModel_->beginFolderSizes(pendingFolders_, root, lastRow);
    if (!runningFolder_.isEmpty() && runningFolderValid_) {
        if (runningFolder_ == pendingFolders_.head()) {
            pendingFolders_.dequeue();
        } else {
            runningFolderValid_ = false;
            folderSizeWatcher_->cancel();
        }
    }
    startFolderSize();
}

void FilePanel::queueFolderSize(const QFileInfo &folder)
{
    const QString path = folder.absoluteFilePath();
    if (!pendingFolders_.contains(path) && (runningFolder_ != path || !runningFolderValid_)) {
        filteredModel_->setFolderSize(path, std::nullopt);
        pendingFolders_.enqueue(path);
        updateSelectionSummary();
        startFolderSize();
    }
}

void FilePanel::startFolderSize()
{
    if (!runningFolder_.isEmpty() || pendingFolders_.isEmpty())
        return;

    runningFolder_ = pendingFolders_.dequeue();
    runningFolderValid_ = true;
    const QString policy = userSettings().value(folderSizeLinksKey).toString();
    scanRunningFolder(policy == QStringLiteral("include") ? ScanLinks::FollowExternal
                      : policy == QStringLiteral("exclude") ? ScanLinks::Skip
                                                            : ScanLinks::DetectExternal);
}

void FilePanel::scanRunningFolder(ScanLinks links)
{
    detectingLinks_ = links == ScanLinks::DetectExternal;
    folderSizeWatcher_->setFuture(QtConcurrent::run([folder = runningFolder_, links](QPromise<DirectoryStats> &promise) {
        if (promise.isCanceled())
            return;
        const DirectoryStats stats = scanDirectory(folder, [&promise] { return promise.isCanceled(); }, links);
        if (!promise.isCanceled())
            promise.addResult(stats);
    }));
}

void FilePanel::selectSearchMatch(int direction)
{
    view_->viewport()->update();
    const QString prefix = searchEdit_->text();
    if (prefix.isEmpty())
        return;

    const QModelIndex root = view_->rootIndex();
    const int count = filteredModel_->rowCount(root);
    if (count == 0)
        return;

    const QModelIndex current = view_->currentIndex();
    const int step = direction < 0 ? -1 : 1;
    int row = direction != 0 && current.isValid() ? (current.row() + step + count) % count
                                                  : (step < 0 ? count - 1 : 0);
    for (int examined = 0; examined < count; ++examined, row = (row + step + count) % count) {
        const QModelIndex candidate = filteredModel_->index(row, 0, root);
        if (matchesSearch(candidate, prefix)) {
            view_->selectionModel()->setCurrentIndex(candidate, QItemSelectionModel::NoUpdate);
            view_->scrollTo(candidate);
            return;
        }
    }
}

void FilePanel::countRow(Totals &totals, const QModelIndex &index) const
{
    if (index.data(NetworkTargetRole).isValid()) {
        ++totals.folders;
        return;
    }
    if (!(index.flags() & Qt::ItemIsSelectable))
        return;
    const auto archived = index.data(VirtualFolderRole);
    if (archived.isValid()) {
        if (archived.toBool())
            ++totals.folders;
        else {
            ++totals.files;
            totals.bytes += index.data(ArchiveSizeRole).toLongLong();
        }
        return;
    }
    const auto item = filteredModel_->rowInfo(index);
    if (!item.isFolder()) {
        ++totals.files;
        totals.bytes += item.size();
        return;
    }
    ++totals.folders;
    const auto path = item.info().absoluteFilePath();
    if (const auto size = filteredModel_->folderSize(path)) {
        totals.bytes += size->bytes;
        totals.incomplete |= size->incomplete;
    } else if (filteredModel_->hasFolderSize(path)) {
        totals.counting = true;
    }
}

void FilePanel::scheduleListingUpdate()
{
    // Coalesce model updates. Marking a row alone never rescans the listing.
    if (listingUpdatePending_)
        return;
    listingUpdatePending_ = true;
    QTimer::singleShot(0, this, [this] {
        listingUpdatePending_ = false;
        if (!loadingDirectory_)
            static_cast<FileTreeView *>(view_)->refreshAutoColumnWidths();
        totals_ = {};
        const auto root = view_->rootIndex();
        const int count = filteredModel_->rowCount(root);
        for (int row = 0; row < count; ++row)
            countRow(totals_, filteredModel_->index(row, 0, root));
        updateSelectionSummary();
    });
}

void FilePanel::updateSelectionSummary()
{
    Totals marked;
    const auto rows = view_->selectionModel()->selectedRows();
    for (const auto &index : rows)
        if (index.parent() == view_->rootIndex())
            countRow(marked, index);

    const auto bytes = [](const Totals &value) {
        auto text = formatByteCount(value.bytes);
        if (value.incomplete)
            text.prepend(u'\u2265');
        return text;
    };
    const QString prefix = QStringLiteral("Files %1/%2    Folders %3/%4    Bytes ")
                               .arg(marked.files).arg(totals_.files).arg(marked.folders).arg(totals_.folders);
    QString suffix;
    if (totals_.counting || marked.counting)
        suffix.append(QStringLiteral(" (counting…)"));
    if (inArchive() && archive_->skipped())
        suffix += QStringLiteral("    Unsafe names skipped: %1").arg(archive_->skipped());
    selectionSummary_->setCounts(prefix, bytes(marked) + QStringLiteral(" / ") + bytes(totals_), suffix);
}

void FilePanel::closeSearch()
{
    searchEdit_->hide();
    searchEdit_->clear();
}

void FilePanel::focusList()
{
    view_->setFocus();
}

void FilePanel::editItemName()
{
    auto *selection = view_->selectionModel();
    const QModelIndexList marked = selection->selectedRows();
    if (marked.size() > 1)
        return;

    const QModelIndex index = marked.isEmpty() ? view_->currentIndex().siblingAtColumn(0) : marked.constFirst();
    if (index.parent() != view_->rootIndex() || !index.flags().testFlag(Qt::ItemIsEditable))
        return;

    selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    view_->scrollTo(index);
    view_->edit(index);
}

void FilePanel::sortFiles(SortColumn column)
{
    const int section = static_cast<int>(column);
    const QHeaderView *header = view_->header();
    auto order = initialSortOrder(column);
    if (header->sortIndicatorSection() == section)
        order = header->sortIndicatorOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
    view_->sortByColumn(section, order);
}

void FilePanel::setActive(bool active)
{
    pathRow_->setStyleSheet(active ? QStringLiteral(
        "QLabel { background-color: %1; color: #ffffff; }").arg(iconOrange.name()) : QString());
}

QString FilePanel::location() const
{
    return archive_ ? archive_->currentPath() : directory_;
}

QString FilePanel::directory() const
{
    return directory_;
}

bool FilePanel::networkContainer() const
{
    return isNetworkContainer(directory_);
}

QString FilePanel::directoryAtCursor() const
{
    const auto target = view_->currentIndex().siblingAtColumn(0).data(NetworkTargetRole);
    if (target.isValid())
        return target.toString();
    if (inArchive())
        return directory_;

    // currentItem() excludes the parent row, so both ".." and files use this folder.
    const QFileInfo item = currentItem();
    const bool folder = item.isDir() || item.isJunction()
        || (item.isSymLink() && QFileInfo(item.symLinkTarget()).isDir());
    return folder ? item.absoluteFilePath() : directory_;
}

QFileInfo FilePanel::currentItem() const
{
    const QModelIndex current = view_->currentIndex();
    if (!current.isValid() || current.parent() != view_->rootIndex())
        return {};
    if (!(current.flags() & Qt::ItemIsSelectable))
        return {};
    return filteredModel_->fileInfo(current);
}

QList<QFileInfo> FilePanel::selectedItems() const
{
    QList<QFileInfo> items = markedItems();
    if (items.isEmpty()) {
        const QFileInfo current = currentItem();
        if (!current.filePath().isEmpty())
            items.append(current);
    }
    return items;
}

bool FilePanel::singleFileSelected() const
{
    const auto marked = view_->selectionModel()->selectedRows();
    const auto index = marked.isEmpty() ? view_->currentIndex() : marked.constFirst();
    return marked.size() <= 1 && index.isValid() && index.parent() == view_->rootIndex()
        && (index.flags() & Qt::ItemIsSelectable) && filteredModel_->rowInfo(index).isFile();
}

QList<QFileInfo> FilePanel::operationItems() const
{
    return resultView() ? topLevelItems(selectedItems()) : selectedItems();
}

QList<QFileInfo> FilePanel::markedItems() const
{
    QList<QFileInfo> items;
    for (const QModelIndex &index : view_->selectionModel()->selectedRows()) {
        if (index.parent() == view_->rootIndex() && (index.flags() & Qt::ItemIsSelectable))
            items.append(filteredModel_->fileInfo(index));
    }
    return items;
}

bool FilePanel::openDirectory(const QString &path, const QString &cursorName)
{
    return openDirectory(path, cursorName, newVisit);
}

void FilePanel::restoreDirectory(const QString &path)
{
    openDirectory(path, QStringLiteral(".."), resetHistory);
}

void FilePanel::connectServer(const QString &path)
{
    if (openDirectory(path))
        connectingServer_ = path.section(u'/', 2, 3);
    focusList();
}

void FilePanel::stepHistory(int direction)
{
    const qsizetype next = historyIndex_ + direction;
    if (next < 0 || next >= history_.size())
        return;
    const QString target = history_.at(next).directory;
    QString cursor = hasParent(directory_) && parentPath(directory_) == target
        ? childName(directory_) : QStringLiteral("..");
    if (!history_.at(next).results && !history_.at(next).cursorPath.isEmpty())
        cursor = QFileInfo(history_.at(next).cursorPath).fileName();
    if (openDirectory(target, cursor, next))
        focusList();
}

bool FilePanel::openDirectory(const QString &path, const QString &cursorName, qsizetype historyDestination)
{
    const QString enteredPath = QDir::fromNativeSeparators(path);
    if (enteredPath.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Enter a folder path."));
        return false;
    }

    leaveTemporary(true);
    renameCursorOffset_ = -1;
    revealPath_.clear();
    connectingServer_.clear();
    QString absolutePath = QDir::isAbsolutePath(enteredPath)
        ? enteredPath : QDir(directory_.isEmpty() ? QDir::homePath() : directory_).absoluteFilePath(enteredPath);
#ifdef Q_OS_WIN
    if (enteredPath == u".." && directory_.startsWith(QStringLiteral("//")))
        absolutePath = parentPath(directory_);
    else if (enteredPath.startsWith(QStringLiteral("//")))
        absolutePath = enteredPath;
    else if (networkContainer() && !QDir::isAbsolutePath(enteredPath))
        absolutePath = directory_ + (directory_ == u"//" ? QString() : QStringLiteral("/")) + enteredPath;
    if (absolutePath.startsWith(QStringLiteral("//"))) {
        while (absolutePath.startsWith(QStringLiteral("///")))
            absolutePath.remove(0, 1);
        while (absolutePath.size() > 2 && absolutePath.endsWith(u'/'))
            absolutePath.chop(1);
    }
#elif defined(Q_OS_LINUX)
    if (enteredPath == u".." && isNetworkPath(directory_)) {
        absolutePath = parentPath(directory_);
    } else if (enteredPath != u"//" && (enteredPath.startsWith(QStringLiteral("//")) || enteredPath.startsWith(QStringLiteral("\\\\"))
                                         || enteredPath.startsWith(QStringLiteral("smb://"), Qt::CaseInsensitive))) {
        absolutePath = LinuxNetwork::addressPath(enteredPath);
        if (absolutePath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Enter a valid server address."));
            return false;
        }
    } else if (networkContainer() && !QDir::isAbsolutePath(enteredPath)) {
        absolutePath = directory_ + (directory_ == u"//" ? QString() : QStringLiteral("/")) + enteredPath;
    }
#endif
    const QString cleanedPath = absolutePath.startsWith(QStringLiteral("//")) ? absolutePath : QDir::cleanPath(absolutePath);
    if (!loadingDirectory_ && localModel_ && historyDestination == newVisit
        && cursorName == QStringLiteral("..") && cleanedPath == directory_
        && !history_.at(historyIndex_).results) {
        return true;
    }
    if (directoryListing_)
        directoryListing_->cancel();
    if (!loadingDirectory_) {
        previousCursorRow_ = view_->currentIndex().row();
        previousCursor_ = view_->currentIndex().data(QFileSystemModel::FileNameRole).toString();
        for (const QModelIndex &index : view_->selectionModel()->selectedRows())
            previousMarks_.insert(index.data(QFileSystemModel::FileNameRole).toString());
        loadingDirectory_ = true;
        filteredModel_->setRowsVisible(false);
    }
    closeSearch();
    requestedDirectory_ = cleanedPath;
    const quint64 request = ++directoryRequest_;
    QTimer::singleShot(1000, this, [this, request] {
        if (!loadingDirectory_ || request != directoryRequest_ || directoryProgress_)
            return;
        focusBeforeProgress_ = QApplication::focusWidget();
        directoryProgress_ = createOperationProgress(window(), QStringLiteral("Opening folder"),
                                                     QStringLiteral("Loading folder contents…"));
        connect(directoryProgress_, &QProgressDialog::canceled, this, [this] {
            cancelDirectoryLoad();
            // A canceled startup folder has nothing to return to.
            if (directory_.isEmpty())
                openDirectory(QDir::homePath());
        });
        directoryProgress_->show();
    });

    directoryListing_ = startTask<DirectorySnapshot>(this, {}, [absolutePath](const auto &canceled) {
        return readDirectory(absolutePath, canceled);
    }, [this, request, path, cursorName, historyDestination](const DirectorySnapshot &listing) {
        if (request != directoryRequest_)
            return;
#ifdef Q_OS_LINUX
        if (!listing.loginAddress.isEmpty()) {
            const QString connecting = connectingServer_.isEmpty() ? listing.loginAddress : connectingServer_;
            cancelDirectoryLoad();
            // Starting the application never asks for a password.
            if (historyDestination != resetHistory
                && askServerLogin(window(), listing.loginAddress.section(u'/', 0, 0),
                                  listing.loginAddress.section(u'/', 1, 1), listing.error)) {
                if (openDirectory(path, cursorName, historyDestination))
                    connectingServer_ = connecting;
            } else if (!listing.networkNames.isEmpty()) {
                applySnapshotDirectory(listing, cursorName, historyDestination);
            } else if (directory_.isEmpty()) {
                openDirectory(QDir::homePath());
            }
            return;
        }
#endif
        if (listing.path.isEmpty()) {
            cancelDirectoryLoad();
            if (historyDestination == resetHistory && directory_.isEmpty()) {
                openDirectory(QDir::homePath());
            } else {
                QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Cannot open folder:\n%1\n%2").arg(path, listing.error));
            }
            return;
        }
        if (!listing.network && listing.error.isEmpty()) {
            loadLocalDirectory(listing.path, cursorName, historyDestination, request);
            return;
        }
        applySnapshotDirectory(listing, cursorName, historyDestination);
    });
    return true;
}

void FilePanel::applySnapshotDirectory(const DirectorySnapshot &listing, const QString &cursorName,
                                   qsizetype historyDestination)
{
    networkModel_->removeRows(0, networkModel_->rowCount());
    const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
    const auto add = [this](const QIcon &icon, const QString &name, const QFileInfo &item, const QString &size,
                            const QString &attributes = {}) {
        auto *entry = new QStandardItem(icon, name);
        entry->setData(name, QFileSystemModel::FileNameRole);
        entry->setData(item.absoluteFilePath(), QFileSystemModel::FilePathRole);
        entry->setData(QVariant::fromValue(item), FileInfoRole);
        entry->setData(attributes, AttributesRole);
        networkModel_->appendRow({entry, new QStandardItem, new QStandardItem(size), new QStandardItem});
    };
    if (hasParent(listing.path))
        add({}, QStringLiteral(".."), {}, {});
    if (!listing.error.isEmpty()) {
        auto *entry = new QStandardItem(style()->standardIcon(QStyle::SP_MessageBoxWarning), QStringLiteral("<read failed>"));
        entry->setData(listing.error, ReadFailureRole);
        entry->setToolTip(QStringLiteral("%1\nPress Enter or Ctrl+R to retry.").arg(listing.error));
        networkModel_->appendRow({entry, new QStandardItem, new QStandardItem, new QStandardItem});
    }
    if (listing.error.isEmpty())
        rememberNetworkServer(listing.path);
#ifdef Q_OS_LINUX
    if (listing.error.isEmpty() && !connectingServer_.isEmpty())
        LinuxNetwork::saveConnection(connectingServer_);
    connectingServer_.clear();
    LinuxVolumes::instance().scanServers();
#endif
    const bool computers = listing.path == u"//";
    for (const auto &name : listing.networkNames) {
        const auto icon = computers ? style()->standardIcon(QStyle::SP_ComputerIcon) : folderIcon;
        auto *entry = new QStandardItem(icon, name);
        entry->setData(name, QFileSystemModel::FileNameRole);
        entry->setData(true, VirtualFolderRole);
        entry->setData(computers ? listing.path + name : listing.path + u'/' + name, NetworkTargetRole);
        networkModel_->appendRow({entry, new QStandardItem, new QStandardItem, new QStandardItem});
    }
    for (qsizetype i = 0; i < listing.items.size(); ++i) {
        const auto &item = listing.items.at(i);
        if (i < listing.details.size()) {
            const auto &details = listing.details.at(i);
            add(details.folder ? folderIcon : fileIcon, item.fileName(), item, {}, listing.attributes.value(i));
            networkModel_->item(networkModel_->rowCount() - 1)->setData(QVariant::fromValue(details), DetailsRole);
            continue;
        }
        const bool dir = item.isDir();
        add(dir ? folderIcon : fileIcon, item.fileName(), item, dir ? QString() : formatByteCount(item.size()),
            listing.attributes.value(i));
    }
    applyDirectory(listing.path, cursorName, historyDestination, networkModel_, {});
    if (!listing.error.isEmpty() && listing.loginAddress.isEmpty() && userSettings().value(QStringLiteral("navigation/showFolderReadWarnings"), true).toBool()) {
        QMessageBox warning(QMessageBox::Warning, QStringLiteral("Cannot read folder"),
                            QStringLiteral("Cannot read folder:\n%1\n%2").arg(QDir::toNativeSeparators(listing.path), listing.error),
                            QMessageBox::Ok, this);
        warning.setTextFormat(Qt::PlainText);
        auto *suppress = new QCheckBox(QStringLiteral("Do not show this warning again"));
        warning.setCheckBox(suppress);
        warning.exec();
        if (suppress->isChecked())
            userSettings().setValue(QStringLiteral("navigation/showFolderReadWarnings"), false);
    }
}

QFileSystemModel *FilePanel::makeLocalModel(const QString &directory)
{
    auto *model = new LocalFileModel(this);
#ifdef Q_OS_WIN
    useGenericIcons(model);
#endif
    // Start watching before enumeration so a write during loading isn't lost.
    // Only one watcher should change the listing. Qt's own watcher can drop
    // the cursor and marks before a replacement directory becomes available.
    auto *watch = new DirectoryWatch(directory, model, [this, model] {
        if (model != localModel_ && model != pendingUpdate_ && !loadingDirectory_)
            return;
        // Throttle instead of restarting on every write during a download.
        if (!watchTimer_->isActive())
            watchTimer_->start(300);
    });
    model->setOption(QFileSystemModel::DontWatchForChanges, watch->active());
    model->setFilter(QDir::AllEntries | QDir::NoDot | QDir::Hidden | QDir::System);
    return model;
}

bool FilePanel::canUpdateListing() const
{
    return !loadingDirectory_ && !temporaryView() && !frozenModel_ && !view_->findChild<QLineEdit *>();
}

void FilePanel::updateWatchedDirectory()
{
    if (!localModel_ && !missingFolder_)
        return;
    if (!canUpdateListing() || pendingUpdate_) {
        watchTimer_->start(500);
        return;
    }
    if (!QFileInfo(directory_).isDir()) {
        if (!missingFolder_) {
            auto &missing = missingFolder_.emplace();
            missing.cursor = view_->currentIndex().data(QFileSystemModel::FileNameRole).toString();
            missing.row = view_->currentIndex().row();
            for (const auto &item : markedItems())
                missing.marks.insert(item.fileName());

            networkModel_->removeRows(0, networkModel_->rowCount());
            if (hasParent(directory_)) {
                auto *parent = new QStandardItem(QStringLiteral(".."));
                parent->setData(QStringLiteral(".."), QFileSystemModel::FileNameRole);
                networkModel_->appendRow(parent);
            }
            auto *status = new QStandardItem(QStringLiteral("<folder is missing>"));
            status->setData(true, ReadFailureRole);
            networkModel_->appendRow(status);
            localModel_->deleteLater();
            localModel_ = nullptr;
            switchListing(networkModel_, {});
            restoreCursor(QStringLiteral(".."));
        }
        const auto remaining = missingFolder_->deadline.remainingTime();
        if (remaining == 0)
            openExistingParent();
        // Keep retrying if no ancestor is available or navigation is canceled.
        watchTimer_->start(remaining ? int(qMin<qint64>(remaining, 300)) : 1000);
        return;
    }

    // Keep the current listing interactive until its replacement is ready.
    // switchListing samples cursor and marks at completion, including any
    // changes the user made while the filesystem model was loading.
    auto *model = makeLocalModel(directory_);
    pendingUpdate_ = model;
    connect(model, &QFileSystemModel::directoryLoaded, this, [this, model](const QString &path) {
        if (path != model->rootPath())
            return;
        QObject::disconnect(model, &QFileSystemModel::directoryLoaded, this, nullptr);
        pendingUpdate_ = nullptr;
        const auto root = model->index(path);
        if (!canUpdateListing() || !root.isValid() || (hasParent(path) && !model->rowCount(root))) {
            model->deleteLater();
            watchTimer_->start(500);
            return;
        }
        auto *previous = localModel_;
        localModel_ = model;
        switchListing(model, root);
        if (missingFolder_) {
            restoreMarks(missingFolder_->marks);
            restoreCursor(missingFolder_->cursor, missingFolder_->row);
            missingFolder_.reset();
        }
        if (previous)
            previous->deleteLater();
    });
    if (!model->setRootPath(directory_).isValid()) {
        pendingUpdate_ = nullptr;
        model->deleteLater();
        watchTimer_->start(1000);
    }
}

void FilePanel::loadLocalDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                                   quint64 request)
{
    auto *model = makeLocalModel(directory);
    connect(model, &QFileSystemModel::directoryLoaded, this,
            [this, model, directory, cursorName, historyDestination, request](const QString &path) {
        if (path != model->rootPath())
            return;
        QObject::disconnect(model, &QFileSystemModel::directoryLoaded, this, nullptr);
        if (request != directoryRequest_) {
            model->deleteLater();
            return;
        }
        const QModelIndex root = model->index(path);
        if (!root.isValid() || (hasParent(directory) && model->rowCount(root) == 0)) {
            model->deleteLater();
            applySnapshotDirectory({directory, {}, false, QStringLiteral("Folder contents could not be read.")},
                                   cursorName, historyDestination);
            return;
        }
        applyDirectory(directory, cursorName, historyDestination, model, root);
    });
    if (!model->setRootPath(directory).isValid()) {
        model->deleteLater();
        applySnapshotDirectory({directory, {}, false, QStringLiteral("Folder contents could not be read.")},
                               cursorName, historyDestination);
    }
}

void FilePanel::finishDirectoryLoad()
{
    scheduleListingUpdate();
    loadingDirectory_ = false;
    requestedDirectory_.clear();
    if (directoryProgress_) {
        const bool restoreFocus = directoryProgress_->isActiveWindow();
        directoryProgress_->hide();
        directoryProgress_->deleteLater();
        directoryProgress_.clear();
        if (restoreFocus && focusBeforeProgress_)
            focusBeforeProgress_->setFocus(Qt::OtherFocusReason);
        focusBeforeProgress_.clear();
    }
    previousMarks_.clear();
    previousCursor_.clear();
}

void FilePanel::cancelDirectoryLoad()
{
    ++directoryRequest_;
    if (directoryListing_)
        directoryListing_->cancel();
    filteredModel_->setRowsVisible(true);
    restoreMarks(previousMarks_);
    restoreCursor(previousCursor_, previousCursorRow_);
    finishDirectoryLoad();
    if (historyIndex_ >= 0 && history_.at(historyIndex_).results)
        displayResults();
}

void FilePanel::applyDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                               QAbstractItemModel *source, const QModelIndex &root)
{
    const bool changed = directory != directory_;
    if (historyDestination >= 0) {
        historyIndex_ = historyDestination;
        history_[historyIndex_].directory = directory;
    } else if (historyDestination == resetHistory) {
        history_ = {Visit{directory, {}, {}}};
        historyIndex_ = 0;
    } else if (changed || historyIndex_ < 0 || history_.at(historyIndex_).results) {
        appendVisit(directory);
    }
    const bool resetSizes = changed || historyDestination >= 0;
    if (resetSizes) {
        pendingFolders_.clear();
        runningFolderValid_ = false;
        folderSizeWatcher_->cancel();
    }

    delete pendingUpdate_.data();
    missingFolder_.reset();
    directory_ = directory;
    filteredModel_->setFolder(source, root, hasParent(directory_), resetSizes);
    view_->setRootIndex(filteredModel_->mapFromSource(root));
    auto *previousModel = localModel_;
    localModel_ = qobject_cast<QFileSystemModel *>(source);
    if (previousModel && previousModel != localModel_)
        previousModel->deleteLater();

    filteredModel_->setRowsVisible(true);
    static_cast<FileTreeView *>(view_)->fitFolderColumns();
    if (!changed)
        restoreMarks(previousMarks_);
    restoreCursor(cursorName, changed ? 0 : previousCursorRow_);
    if (renameCursorOffset_ >= 0 && currentItem().fileName() == cursorName) {
        const auto index = view_->currentIndex();
        const int rowHeight = view_->visualRect(index).height();
        const int step = view_->verticalScrollMode() == QAbstractItemView::ScrollPerPixel ? rowHeight : 1;
        view_->verticalScrollBar()->setValue((index.row() - renameCursorOffset_) * step);
    }
    if (!revealPath_.isEmpty())
        history_[historyIndex_].cursorPath = revealPath_;
    // Enter on a search result moves the cursor without marking the hit.
    if (!revealPath_.isEmpty() && currentItem().absoluteFilePath() == revealPath_)
        view_->selectionModel()->select(view_->currentIndex(), QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
    revealPath_.clear();

    showDirectoryPath();
    pathStack_->setCurrentWidget(pathLabel_);
    driveBar_->setDirectory(directory_);
    finishDirectoryLoad();
    if (history_.at(historyIndex_).results)
        displayResults();
    if (changed) {
        emit directoryChanged(directory_);
        emit locationChanged();
    }
}

void FilePanel::showDirectoryPath()
{
    const QString nativePath = directory_ == u"//" ? QStringLiteral("Network") : QDir::toNativeSeparators(directory_);
#ifdef Q_OS_LINUX
    pathLabel_->setText(directory_ == u"//" ? nativePath : LinuxNetwork::displayPath(directory_));
#else
    pathLabel_->setText(nativePath);
#endif
    pathLabel_->setToolTip(QStringLiteral("Click to edit or copy the path\n%1").arg(nativePath));
    pathEdit_->setText(nativePath);
}

void FilePanel::unmarkTransferred(const QSet<QString> &paths)
{
    QItemSelection completed;
    for (const auto &index : view_->selectionModel()->selectedRows()) {
        if (paths.contains(filteredModel_->fileInfo(index).absoluteFilePath()))
            completed.select(index, index);
    }
    view_->selectionModel()->select(completed, QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
}

void FilePanel::switchListing(QAbstractItemModel *source, const QModelIndex &root)
{
    const auto cursor = view_->currentIndex().data(QFileSystemModel::FileNameRole).toString();
    const int cursorRow = view_->currentIndex().row();
    const int scroll = view_->verticalScrollBar()->value();
    QSet<QString> marks;
    for (const auto &item : markedItems())
        marks.insert(item.fileName());
    filteredModel_->setFolder(source, root, hasParent(directory_), false);
    view_->setRootIndex(filteredModel_->mapFromSource(root));
    restoreMarks(marks);
    restoreCursor(cursor, cursorRow);
    view_->verticalScrollBar()->setValue(scroll);
    scheduleListingUpdate();
}

void FilePanel::freezeListing()
{
    // Network, search and archive listings are already snapshots. Keep the live
    // local model watching in the background while marks change on a stable list.
    if (!localModel_ || loadingDirectory_ || temporaryView() || frozenModel_)
        return;
    frozenModel_ = new QStandardItemModel(this);
    frozenModel_->setColumnCount(localModel_->columnCount());
    for (int column = 0; column < frozenModel_->columnCount(); ++column)
        frozenModel_->setHeaderData(column, Qt::Horizontal, localModel_->headerData(column, Qt::Horizontal));
    const auto root = localModel_->index(directory_);
    for (int row = 0; row < localModel_->rowCount(root); ++row) {
        const auto index = localModel_->index(row, 0, root);
        const auto info = localModel_->fileInfo(index);
        auto *entry = new QStandardItem(localModel_->fileIcon(index), localModel_->fileName(index));
        entry->setData(localModel_->fileName(index), QFileSystemModel::FileNameRole);
        entry->setData(localModel_->filePath(index), QFileSystemModel::FilePathRole);
        entry->setData(QVariant::fromValue(info), FileInfoRole);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        entry->setData(fileAttributeText(info.absoluteFilePath()), AttributesRole);
#endif
        frozenModel_->appendRow(entry);
    }
    switchListing(frozenModel_, {});
}

void FilePanel::resumeListing()
{
    if (!frozenModel_)
        return;
    if (filteredModel_->sourceModel() == frozenModel_ && localModel_)
        switchListing(localModel_, localModel_->index(directory_));
    frozenModel_->deleteLater();
    frozenModel_ = nullptr;
}

void FilePanel::refresh()
{
    if (inArchive()) {
        showArchiveFolder(currentItem().fileName());
        return;
    }
    if (missingFolder_ && !temporaryView()) {
        updateWatchedDirectory();
        return;
    }
    if (!loadingDirectory_ && !directory_.isEmpty())
        openDirectory(directory_, currentItem().fileName(), historyIndex_);
}

void FilePanel::refreshNetworkDirectory()
{
    if (fileSystemView() && !loadingDirectory_ && isNetworkPath(directory_)) {
        const QFileInfo item = currentItem();
        openDirectory(directory_, item.fileName().isEmpty() ? QStringLiteral("..") : item.fileName());
    }
}

void FilePanel::focusRenamedItem(const QFileInfo &item, const QString &name)
{
    if (temporaryView() || loadingDirectory_ || directory_ != item.absolutePath())
        return;
    // Reload the sorted listing so the old and new names cannot coexist during a watcher update.
    const QRect rect = view_->visualRect(view_->currentIndex());
    if (openDirectory(directory_, name)) {
        if (rect.height() > 0)
            renameCursorOffset_ = qMax(0, rect.top() / rect.height());
        if (previousMarks_.remove(item.fileName()))
            previousMarks_.insert(name);
    }
}

void FilePanel::focusCreatedFolder(const QString &directory, const QString &name)
{
    if (directory_ != directory || (loadingDirectory_ && requestedDirectory_ != directory))
        return;
    if (!loadingDirectory_ && localModel_) {
        const QModelIndex index = filteredModel_->mapFromSource(localModel_->index(QDir(directory).filePath(name)));
        if (index.isValid()) {
            view_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
            view_->scrollTo(index);
            return;
        }
    }
    openDirectory(directory, name);
}

void FilePanel::restoreCursor(const QString &name, int fallbackRow)
{
    const QModelIndex root = view_->rootIndex();
    QModelIndex destination = filteredModel_->index(0, 0, root);
    if (!name.isEmpty() && name != QStringLiteral("..")) {
        const int count = filteredModel_->rowCount(root);
        if (fallbackRow > 0 && count > 0)
            destination = filteredModel_->index(qMin(fallbackRow, count - 1), 0, root);
        for (int row = 0; row < count; ++row) {
            const QModelIndex item = filteredModel_->index(row, 0, root);
            const auto sensitivity = networkContainer() ? Qt::CaseInsensitive : Qt::CaseSensitive;
            const int role = resultView() ? QFileSystemModel::FilePathRole : QFileSystemModel::FileNameRole;
            if (item.data(role).toString().compare(name, sensitivity) == 0) {
                destination = item;
                break;
            }
        }
    }
    if (destination.isValid()) {
        view_->selectionModel()->setCurrentIndex(destination, QItemSelectionModel::NoUpdate);
        view_->scrollTo(destination);
    }
}

void FilePanel::restoreMarks(const QSet<QString> &names)
{
    if (names.isEmpty())
        return;
    const QModelIndex root = view_->rootIndex();
    QItemSelection marks;
    for (int row = 0; row < filteredModel_->rowCount(root); ++row) {
        const QModelIndex item = filteredModel_->index(row, 0, root);
        if (names.contains(item.data(QFileSystemModel::FileNameRole).toString()))
            marks.select(item, item);
    }
    view_->selectionModel()->select(marks, QItemSelectionModel::Select | QItemSelectionModel::Rows);
}

void FilePanel::showTemporary(QStandardItemModel *model, const QString &title, const QString &cursor)
{
    closeSearch();
    if (!temporaryView()) {
        savedCursor_ = view_->currentIndex().data(QFileSystemModel::FileNameRole).toString();
        for (const auto &item : markedItems())
            savedMarks_.insert(item.fileName());
    } else {
        temporaryModel_->deleteLater();
    }
    temporaryModel_ = model;
    filteredModel_->setFolder(model, {}, true, false);
    view_->setRootIndex({});
    static_cast<FileTreeView *>(view_)->setDateColumnHidden(inArchive());
    static_cast<FileTreeView *>(view_)->fitFolderColumns();
    pathLabel_->setText(title);
    pathLabel_->setToolTip(title);
    pathStack_->setCurrentWidget(pathLabel_);
    restoreCursor(cursor);
    scheduleListingUpdate();
    emit currentItemChanged();
    focusList();
}

void FilePanel::leaveTemporary(bool navigating)
{
    if (!temporaryView())
        return;
    if (resultView()) {
        history_[historyIndex_].cursorPath = currentItem().absoluteFilePath();
        if (!navigating)
            appendVisit(directory_);
    }
    temporaryModel_->deleteLater();
    temporaryModel_ = nullptr;
    archive_.reset();
    emit locationChanged();
    static_cast<FileTreeView *>(view_)->setDateColumnHidden(false);
    resultPath_->hide();
    const QModelIndex root = localModel_ ? localModel_->index(directory_) : QModelIndex();
    QAbstractItemModel *model = networkModel_;
    if (localModel_)
        model = localModel_;
    filteredModel_->setFolder(model, root, hasParent(directory_), false);
    view_->setRootIndex(filteredModel_->mapFromSource(root));
    static_cast<FileTreeView *>(view_)->fitFolderColumns();
    showDirectoryPath();
    previousMarks_.swap(savedMarks_);
    restoreMarks(previousMarks_);
    previousMarks_.clear();
    restoreCursor(savedCursor_);
    scheduleListingUpdate();
    emit currentItemChanged();
    focusList();
}

std::shared_ptr<const ZipSource> FilePanel::archiveSource() const
{
    return archive_ ? std::make_shared<ZipSource>(archive_->source()) : nullptr;
}

void FilePanel::showArchiveNotice()
{
    QMessageBox::information(this, QStringLiteral("ZIP archive"),
        QStringLiteral("Launching, editing and clipboard operations are unavailable inside ZIP archives. Press F5 to extract files."));
}

void FilePanel::showArchiveFolder(const QString &cursor)
{
    auto *model = new QStandardItemModel(this);
    model->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Ext"),
                                      QStringLiteral("Size"), QStringLiteral("Date Modified")});
    const auto path = archive_->currentPath();
    const auto folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    const auto fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
    const auto add = [&](const ZipBrowser::Entry &entry) {
        auto *row = new QStandardItem(entry.folder ? folderIcon : fileIcon, entry.name);
        row->setData(entry.name, QFileSystemModel::FileNameRole);
        row->setData(entry.folder, VirtualFolderRole);
        row->setData(entry.size, ArchiveSizeRole);
        if (entry.name != u"..") {
            row->setData(path + entry.name, QFileSystemModel::FilePathRole);
            row->setData(QVariant::fromValue(QFileInfo(path + entry.name)), FileInfoRole);
        }
        auto *size = new QStandardItem(entry.folder ? QString() : formatByteCount(entry.size));
        model->appendRow({row, new QStandardItem, size, new QStandardItem});
    };
    add({QStringLiteral(".."), true, 0});
    for (const auto &entry : archive_->children())
        add(entry);
    showTemporary(model, QDir::toNativeSeparators(path), cursor);
    emit locationChanged();
}

void FilePanel::appendVisit(const QString &directory, const QList<QFileInfo> &files, const DetailsByPath &details)
{
    history_.resize(historyIndex_ + 1);
    history_.append(Visit{directory, files, {}, !files.isEmpty(), details});
    historyIndex_ = history_.size() - 1;
}

void FilePanel::removeResults(const QSet<QString> &paths)
{
    for (auto &visit : history_) {
        if (!visit.results)
            continue;
        const auto removed = visit.files.removeIf([&](const QFileInfo &file) {
            const auto path = file.absoluteFilePath();
            return paths.contains(path) || hasSelectedAncestor(path, paths);
        });
        if (!removed || !resultView() || &visit != &history_.at(historyIndex_))
            continue;
        for (int row = temporaryModel_->rowCount() - 1; row >= 0; --row) {
            const auto path = temporaryModel_->item(row)->data(QFileSystemModel::FilePathRole).toString();
            if (paths.contains(path) || hasSelectedAncestor(path, paths))
                temporaryModel_->removeRow(row);
        }
        const auto title = QStringLiteral("Search results (%1) - %2").arg(visit.files.size())
                               .arg(QDir::toNativeSeparators(directory_));
        pathLabel_->setText(title);
        pathLabel_->setToolTip(title);
        scheduleListingUpdate();
        emit currentItemChanged();
    }
}

void FilePanel::showResults(const QList<QFileInfo> &files, const DetailsByPath &details)
{
    if (files.isEmpty() || loadingDirectory_ || inArchive())
        return;
    if (resultView())
        history_[historyIndex_].cursorPath = currentItem().absoluteFilePath();
    appendVisit(directory_, files, details);
    displayResults();
}

void FilePanel::displayResults()
{
    const auto &visit = history_.at(historyIndex_);
    const auto &files = visit.files;
    auto *model = new QStandardItemModel(this);
    model->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Ext"),
                                      QStringLiteral("Size"), QStringLiteral("Date Modified")});
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    model->setColumnCount(attrColumn + 1);
#endif
    const auto icon = style()->standardIcon(QStyle::SP_FileIcon);
    const auto folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    for (const auto &file : files) {
        const auto known = visit.details.constFind(file.absoluteFilePath());
        const bool dir = known != visit.details.cend() ? known->folder : file.isDir();
        auto *entry = new QStandardItem(dir ? folderIcon : icon, file.fileName());
        if (known != visit.details.cend())
            entry->setData(QVariant::fromValue(*known), DetailsRole);
        entry->setData(file.fileName(), QFileSystemModel::FileNameRole);
        entry->setData(file.absoluteFilePath(), QFileSystemModel::FilePathRole);
        entry->setData(QVariant::fromValue(file), FileInfoRole);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        entry->setData(QStringLiteral(""), AttributesRole);
#endif
        model->appendRow({entry, new QStandardItem, new QStandardItem, new QStandardItem});
    }
    resultPath_->show();
    showTemporary(model, QStringLiteral("Search results (%1) - %2").arg(files.size())
                             .arg(QDir::toNativeSeparators(directory_)), visit.cursorPath);
    refreshResultAttributes();
}

void FilePanel::renameResults(const RenamedItems &renamed)
{
    if (resultView() && renamed.includesFolders) {
        filteredModel_->renameFolderSizes(renamed);
        for (auto &path : pendingFolders_)
            path = renamed.updatedPath(path);
        if (runningFolderValid_ && renamed.updatedPath(runningFolder_) != runningFolder_) {
            pendingFolders_.prepend(renamed.updatedPath(runningFolder_));
            runningFolderValid_ = false;
            folderSizeWatcher_->cancel();
        }
    }
    for (auto &visit : history_) {
        visit.cursorPath = renamed.updatedPath(visit.cursorPath);
        if (!visit.results)
            continue;
        const bool visible = resultView() && &visit == &history_.at(historyIndex_);
        bool changed = false;
        for (qsizetype i = 0; i < visit.files.size(); ++i) {
            auto &file = visit.files[i];
            if (!renamed.update(file) || !visible)
                continue;
            // The proxy sorts the rows. Editing the source in place preserves marks and cursor.
            temporaryModel_->setItemData(temporaryModel_->index(i, 0), {
                {Qt::DisplayRole, file.fileName()},
                {QFileSystemModel::FileNameRole, file.fileName()},
                {QFileSystemModel::FilePathRole, file.absoluteFilePath()},
                {FileInfoRole, QVariant::fromValue(file)}
            });
            changed = true;
        }
        if (changed) {
            view_->scrollTo(view_->currentIndex());
            refreshResultAttributes();
            emit currentItemChanged();
        }
    }
}

void FilePanel::refreshResultAttributes(bool changed)
{
    // Attributes found by the search are out of date once the user changes them.
    if (changed) {
        for (auto &visit : history_)
            for (auto &item : visit.details)
                item.attributes.clear();
    }
    if (!resultView())
        return;
    if (attributeReader_)
        attributeReader_->cancel();
    const auto &files = history_.at(historyIndex_).files;
    const auto &details = history_.at(historyIndex_).details;
    auto *model = temporaryModel_;
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    // Search results may span slow shares. Keep attribute reads off the UI thread.
    attributeReader_ = startTask<QStringList>(this, {}, [files, details](const auto &canceled) {
        QStringList result;
        for (const auto &file : files) {
            if (canceled())
                break;
            const auto path = file.absoluteFilePath();
            const auto known = details.constFind(path);
            result.append(known != details.cend() && !known->attributes.isEmpty()
                              ? known->attributes : fileAttributeText(path));
        }
        return result;
    }, [target = QPointer<QStandardItemModel>(model), files](const QStringList &values) {
        if (!target)
            return;
        // Completed moves and deletions may have removed rows during the read.
        int row = 0;
        for (int i = 0; i < values.size() && row < target->rowCount(); ++i) {
            auto *entry = target->item(row);
            if (entry->data(QFileSystemModel::FilePathRole).toString() == files.at(i).absoluteFilePath()) {
                entry->setData(values.at(i), AttributesRole);
                ++row;
            }
        }
    });
    connect(model, &QObject::destroyed, attributeReader_.data(), &QFutureWatcherBase::cancel);
#endif
}

void FilePanel::revealFile(const QFileInfo &file)
{
    if (openDirectory(file.absolutePath(), file.fileName()))
        revealPath_ = file.absoluteFilePath();
}

void FilePanel::openItem(const QModelIndex &index)
{
    const auto target = index.siblingAtColumn(0).data(NetworkTargetRole);
    if (target.isValid()) {
        openDirectory(target.toString());
        return;
    }
    if (index.siblingAtColumn(0).data(ReadFailureRole).isValid()) {
        refresh();
        return;
    }
    if (inArchive()) {
        const auto row = index.siblingAtColumn(0);
        const QString name = row.data(QFileSystemModel::FileNameRole).toString();
        if (name == u"..") {
            goUp();
        } else if (row.data(VirtualFolderRole).toBool()) {
            archive_->enter(name);
            showArchiveFolder();
        } else {
            showArchiveNotice();
        }
        return;
    }
    if (temporaryView()) {
        revealFile(filteredModel_->fileInfo(index));
        return;
    }
    if (index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral("..")) {
        goUp();
        return;
    }
    const QFileInfo entry = filteredModel_->fileInfo(index);
    if (filteredModel_->rowInfo(index).isFolder()) {
        openDirectory(entry.absoluteFilePath());
        return;
    }
    if (entry.suffix().compare(QStringLiteral("zip"), Qt::CaseInsensitive) == 0 && entry.isFile()) {
        auto archive = ZipBrowser::open(this, entry.absoluteFilePath());
        if (archive) {
            archive_ = std::move(archive);
            showArchiveFolder();
        }
        return;
    }
#ifdef Q_OS_LINUX
    if (fileExtension(entry.fileName()).isEmpty()) {
        const QFileInfo program(entry.absoluteFilePath());
        if (program.isFile() && program.isExecutable()) {
            if (!QProcess::startDetached(program.absoluteFilePath(), {}, program.absolutePath()))
                QMessageBox::warning(this, QStringLiteral("Run file"), QStringLiteral("Cannot run:\n%1").arg(program.fileName()));
            return;
        }
    }
#endif
    if (isNetworkPath(entry.absoluteFilePath())) {
        startTask<bool>(this, QStringLiteral("Opening network file…"), [entry](const auto &canceled) {
            const QString target = linkTarget(entry);
            return !canceled() && QFileInfo::exists(target) && FilePrograms::openAssociatedFile(target);
        }, [this, entry](bool opened) {
            if (!opened)
                QMessageBox::warning(this, QStringLiteral("Open file"), QStringLiteral("Cannot open:\n%1").arg(entry.fileName()));
        });
        return;
    }
    const QFileInfo item(linkTarget(entry));
    if (item.isDir()) {
        openDirectory(entry.absoluteFilePath());
    } else if (!item.exists() || !FilePrograms::openAssociatedFile(item.absoluteFilePath())) {
        QMessageBox::warning(this, QStringLiteral("Open file"), QStringLiteral("Cannot open:\n%1").arg(entry.fileName()));
    }
}

void FilePanel::goUp()
{
    if (inArchive() && !archive_->atRoot()) {
        showArchiveFolder(archive_->up());
        return;
    }
    if (temporaryView()) {
        leaveTemporary();
        return;
    }
    if (openExistingParent())
        focusList();
}

bool FilePanel::openExistingParent()
{
    QString child = directory_;
    while (hasParent(child)) {
        const QString parent = parentPath(child);
        if ((!localModel_ && !missingFolder_) || QFileInfo(parent).isDir())
            return openDirectory(parent, childName(child));
        child = parent;
    }
    return false;
}

void FilePanel::editPath()
{
    pathEdit_->setText(QDir::toNativeSeparators(directory_));
    pathStack_->setCurrentWidget(pathEdit_);
    pathEdit_->setFocus();
    pathEdit_->selectAll();
}

void FilePanel::showDriveMenu()
{
    driveBar_->showMenu();
}
