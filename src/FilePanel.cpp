#include "FilePanel.h"

#include "DirectoryScan.h"
#include "FilePrograms.h"
#include "FileSize.h"
#include "NetworkTask.h"

#include <QApplication>
#include <QCollator>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QDirListing>
#include <QFileSystemModel>
#include <QFont>
#include <QFutureWatcher>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPromise>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <optional>

struct DirectorySnapshot
{
    QString path;
    QList<QFileInfo> items;
};

namespace {

constexpr int FileInfoRole = Qt::UserRole + 50;
constexpr qsizetype newVisit = -1;
constexpr qsizetype resetHistory = -2;

class FileTreeView final : public QTreeView
{
public:
    using QTreeView::QTreeView;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() != Qt::Key_PageUp && event->key() != Qt::Key_PageDown) {
            QTreeView::keyPressEvent(event);
            return;
        }

        const auto direction = event->key() == Qt::Key_PageUp ? MovePageUp : MovePageDown;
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
};

QStringView fileExtension(QStringView name)
{
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? name.mid(dot + 1) : QStringView();
}

bool matchesSearch(const QModelIndex &index, const QString &prefix)
{
    const QString name = index.siblingAtColumn(0).data(QFileSystemModel::FileNameRole).toString();
    return !prefix.isEmpty() && name != QStringLiteral("..") && name.startsWith(prefix, Qt::CaseInsensitive);
}

class FileSelectionDelegate final : public QStyledItemDelegate
{
public:
    FileSelectionDelegate(FilePanel *panel, QTreeView *view, const QLineEdit *searchEdit)
        : QStyledItemDelegate(view), panel_(panel), view_(view), searchEdit_(searchEdit)
    {
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        auto *editor = new QLineEdit(parent);
        editor->setAccessibleName(QStringLiteral("New item name"));
        return editor;
    }

    void setEditorData(QWidget *editor, const QModelIndex &index) const override;
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const bool marked = option.state.testFlag(QStyle::State_Selected);
        const bool searchCursor = !searchEdit_->isHidden()
            && index.siblingAtColumn(0) == view_->currentIndex().siblingAtColumn(0)
            && matchesSearch(index, searchEdit_->text());
        if (!marked && !searchCursor) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        item.state.setFlag(QStyle::State_Selected, searchCursor);
        if (marked)
            item.palette.setColor(searchCursor ? QPalette::HighlightedText : QPalette::Text, QColor(197, 89, 11));
        QStyle *style = item.widget ? item.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);
        if (searchCursor && index.column() == 0)
            painter->fillRect(QRect(item.rect.topLeft(), QSize(2, item.rect.height())), item.palette.accent());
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
};

bool hasParent(const QString &path)
{
    if (path.startsWith(QStringLiteral("//")))
        return path.mid(2).split(u'/', Qt::SkipEmptyParts).size() > 2;
    return !QDir(path).isRoot();
}

QString parentPath(const QString &path)
{
    QString parent = path.left(path.lastIndexOf(u'/'));
    if (parent.isEmpty() || parent.endsWith(u':'))
        parent += u'/';
    return parent;
}

QString linkTarget(const QFileInfo &item)
{
    if (item.isJunction())
        return item.junctionTarget();
    if (item.isSymLink())
        return item.symLinkTarget();
    return item.absoluteFilePath();
}

DirectorySnapshot readNetworkDirectory(const QString &path, const std::function<bool()> &canceled)
{
    const QFileInfo entry(path);
    const QFileInfo folder(linkTarget(entry));
    if (!folder.isDir() || !folder.isReadable())
        return {};
    const QString canonical = entry.isJunction() || entry.isSymLink() ? folder.canonicalFilePath() : QString();
    DirectorySnapshot listing{QDir::cleanPath(canonical.isEmpty() ? folder.absoluteFilePath() : canonical), {}};
    for (const auto &item : QDirListing(listing.path, QDirListing::IteratorFlag::IncludeHidden)) {
        if (canceled())
            break;
        QFileInfo info = item.fileInfo();
        info.stat();
        listing.items.append(info);
    }
    return listing;
}

}

class PanelFileModel final : public QSortFilterProxyModel
{
public:
    explicit PanelFileModel(QFileSystemModel *files, QObject *parent)
        : QSortFilterProxyModel(parent), files_(files)
    {
        setSourceModel(files);
        names_.setCaseSensitivity(Qt::CaseInsensitive);
        names_.setNumericMode(true);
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
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    QFileInfo fileInfo(const QModelIndex &index) const
    {
        return sourceFileInfo(mapToSource(index));
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override
    {
        if (role == Qt::DisplayRole && index.column() == static_cast<int>(FilePanel::SortColumn::Modified))
            return fileInfo(index).lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (role == Qt::DisplayRole && index.column() == static_cast<int>(FilePanel::SortColumn::Type)) {
            const QFileInfo item = fileInfo(index);
            const QString name = index.siblingAtColumn(0).data(QFileSystemModel::FileNameRole).toString();
            return item.isDir() || item.isJunction() ? QString() : fileExtension(name).toString();
        }
        if (role == Qt::DisplayRole && index.column() == 1) {
            const auto size = sizes_.constFind(index.siblingAtColumn(0).data(QFileSystemModel::FilePathRole).toString());
            if (size != sizes_.cend()) {
                if (!*size)
                    return QStringLiteral("?");
                QString formatted = formatByteCount((*size)->bytes);
                if ((*size)->incomplete)
                    formatted.prepend(u'≥');
                return formatted;
            }
            const QFileInfo item = fileInfo(index);
            if (item.isFile())
                return formatByteCount(item.size());
        }
        return QSortFilterProxyModel::data(index, role);
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        auto result = QSortFilterProxyModel::flags(index);
        if (index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
            result &= ~(Qt::ItemIsSelectable | Qt::ItemIsEditable);
        else if (index.isValid() && index.column() == static_cast<int>(FilePanel::SortColumn::Name))
            result |= Qt::ItemIsEditable;
        else
            result &= ~Qt::ItemIsEditable;
        return result;
    }

    bool hasFolderSize(const QString &path) const { return sizes_.contains(path); }
    std::optional<DirectoryStats> folderSize(const QString &path) const { return sizes_.value(path); }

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
    QFileInfo sourceFileInfo(const QModelIndex &index) const
    {
        const QModelIndex name = index.siblingAtColumn(0);
        return sourceModel() == files_ ? files_->fileInfo(name) : name.data(FileInfoRole).value<QFileInfo>();
    }

    void notifyFolderSizeChanged(const QString &path)
    {
        for (int row = 0; row < rowCount(mapFromSource(folder_)); ++row) {
            const QModelIndex item = index(row, 0, mapFromSource(folder_));
            if (item.data(QFileSystemModel::FilePathRole).toString() == path) {
                const QModelIndex sizeIndex = item.siblingAtColumn(1);
                emit dataChanged(sizeIndex, sizeIndex, {Qt::DisplayRole});
                break;
            }
        }
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (parent != folder_)
            return true;
        if (sourceModel()->index(row, 0, parent).data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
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

        const QFileInfo leftInfo = sourceFileInfo(leftNameIndex);
        const QFileInfo rightInfo = sourceFileInfo(rightNameIndex);
        const bool leftIsFolder = leftInfo.isDir() || leftInfo.isJunction();
        const bool rightIsFolder = rightInfo.isDir() || rightInfo.isJunction();
        if (leftIsFolder != rightIsFolder)
            return ascending ? leftIsFolder : rightIsFolder;
        if (leftIsFolder) {
            const int comparison = names_.compare(leftName, rightName);
            return ascending ? comparison < 0 : comparison > 0;
        }

        switch (static_cast<FilePanel::SortColumn>(left.column())) {
        case FilePanel::SortColumn::Size:
            if (leftInfo.size() != rightInfo.size())
                return leftInfo.size() < rightInfo.size();
            break;
        case FilePanel::SortColumn::Type: {
            const int comparison = names_.compare(fileExtension(leftName), fileExtension(rightName));
            if (comparison != 0)
                return comparison < 0;
            break;
        }
        case FilePanel::SortColumn::Modified:
            if (leftInfo.lastModified() != rightInfo.lastModified())
                return leftInfo.lastModified() < rightInfo.lastModified();
            break;
        case FilePanel::SortColumn::Name:
            break;
        }
        return names_.compare(leftName, rightName) < 0;
    }

private:
    QFileSystemModel *files_;
    QHash<QString, std::optional<DirectoryStats>> sizes_;
    QPersistentModelIndex folder_;
    bool showParent_ = false;
    QCollator names_;
};

void FileSelectionDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *line = static_cast<QLineEdit *>(editor);
    const QString name = index.data().toString();
    const QFileInfo item = static_cast<const PanelFileModel *>(index.model())->fileInfo(index);
    const QStringView extension = fileExtension(name);
    const qsizetype selectionEnd = item.isDir() || item.isJunction() || extension.isEmpty()
        ? name.size() : name.size() - extension.size() - 1;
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
      pathLabel_(new QLabel(this)),
      pathEdit_(new QLineEdit(this)),
      pathStack_(new QStackedWidget(this)),
      searchEdit_(new QLineEdit(this)),
      driveBar_(new QHBoxLayout),
      view_(new FileTreeView(this)),
      selectionSummary_(new QLabel(this)),
      model_(new QFileSystemModel(this)),
      networkModel_(new QStandardItemModel(this)),
      filteredModel_(new PanelFileModel(model_, this)),
      folderSizeWatcher_(new QFutureWatcher<DirectoryStats>(this))
{
    pathEdit_->setAccessibleName(QStringLiteral("%1 directory path").arg(name));
    pathLabel_->setAccessibleName(QStringLiteral("%1 current path").arg(name));
    pathLabel_->setTextFormat(Qt::PlainText);
    pathLabel_->setCursor(Qt::PointingHandCursor);
    pathLabel_->setFocusPolicy(Qt::StrongFocus);
    pathLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pathLabel_->installEventFilter(this);
    pathEdit_->installEventFilter(this);
    pathStack_->addWidget(pathLabel_);
    pathStack_->addWidget(pathEdit_);
    view_->setAccessibleName(name);
    selectionSummary_->setAccessibleName(QStringLiteral("%1 selection total").arg(name));
    selectionSummary_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    selectionSummary_->setMinimumHeight(selectionSummary_->fontMetrics().height());
    searchEdit_->setAccessibleName(QStringLiteral("%1 file search").arg(name));
    searchEdit_->setPlaceholderText(QStringLiteral("Find files and folders by name"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->hide();

    auto *layout = new QVBoxLayout(this);
    driveBar_->addStretch(1);
    layout->addLayout(driveBar_);
    layout->addWidget(pathStack_);
    layout->addWidget(searchEdit_);
    layout->addWidget(view_, 1);
    layout->addWidget(selectionSummary_);

    model_->setFilter(QDir::AllEntries | QDir::NoDot | QDir::Hidden | QDir::System);
    networkModel_->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Type"), QStringLiteral("Date Modified")});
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
    view_->sortByColumn(static_cast<int>(SortColumn::Type), Qt::AscendingOrder);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    view_->resizeColumnToContents(2);
    view_->setColumnWidth(3, 145);

    connect(pathEdit_, &QLineEdit::returnPressed, this, [this] {
        if (openDirectory(pathEdit_->text()))
            focusList();
    });
    connect(view_, &QTreeView::activated, this, &FilePanel::openItem);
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
        else
            restoreCursor(false);
    });
    connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString &path) {
        if (QDir::cleanPath(path) == directory_)
            restoreCursor(true);
    });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::selectionChanged);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::updateSelectionSummary);
    connect(view_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, &FilePanel::currentItemChanged);
    connect(folderSizeWatcher_, &QFutureWatcher<DirectoryStats>::finished, this, [this] {
        if (runningFolderValid_) {
            if (!folderSizeWatcher_->isCanceled() && folderSizeWatcher_->future().resultCount() != 0) {
                filteredModel_->setFolderSize(runningFolder_, folderSizeWatcher_->result());
            } else {
                filteredModel_->forgetFolderSize(runningFolder_);
            }
            updateSelectionSummary();
        }
        runningFolder_.clear();
        startFolderSize();
    });
    auto *parentShortcut = new QShortcut(QKeySequence(Qt::Key_Backspace), view_);
    parentShortcut->setContext(Qt::WidgetShortcut);
    connect(parentShortcut, &QShortcut::activated, this, &FilePanel::goUp);

    openDirectory(QDir::homePath());
    refreshDriveButtons();
    auto *driveRefresh = new QTimer(this);
    connect(driveRefresh, &QTimer::timeout, this, &FilePanel::refreshDriveButtons);
    driveRefresh->start(2000);
}

FilePanel::~FilePanel()
{
    if (networkListing_)
        networkListing_->cancel();
    folderSizeWatcher_->cancel();
}

bool FilePanel::eventFilter(QObject *object, QEvent *event)
{
    if (object == view_->viewport() && event->type() == QEvent::MouseButtonPress)
        pendingCursorName_.clear();
    if (object == pathLabel_ && event->type() == QEvent::MouseButtonRelease
        && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
        editPath();
        return true;
    }
    if (event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (object == view_ && key->modifiers() == Qt::AltModifier
            && (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right)) {
            stepHistory(key->key() == Qt::Key_Left ? -1 : 1);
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
            if (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down) {
                selectSearchMatch(key->key() == Qt::Key_Up ? -1 : 1);
                return true;
            }
        }
    }
    return QWidget::eventFilter(object, event);
}

bool FilePanel::handleSelectionKey(const QKeyEvent *key)
{
    const bool up = key->key() == Qt::Key_Up;
    const bool down = key->key() == Qt::Key_Down;
    const bool markAndMove = (up || down) && key->modifiers() == Qt::ShiftModifier;
    if (!markAndMove && key->modifiers() != Qt::NoModifier)
        return false;

    const bool insert = key->key() == Qt::Key_Insert;
    const bool space = key->key() == Qt::Key_Space;
    if (!insert && !space && !up && !down)
        return false;
    pendingCursorName_.clear();
    auto *selection = view_->selectionModel();
    const QModelIndex current = view_->currentIndex();
    if (!current.isValid())
        return false;

    if (markAndMove) {
        if (current.flags().testFlag(Qt::ItemIsSelectable))
            selection->select(current, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    } else if (insert || space) {
        const QFileInfo item = currentItem();
        if (!item.filePath().isEmpty()) {
            const bool countFolder = space && (item.isDir() || item.isJunction());
            selection->select(current, (countFolder ? QItemSelectionModel::Select : QItemSelectionModel::Toggle)
                                       | QItemSelectionModel::Rows);
            if (countFolder)
                queueFolderSize(item);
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

void FilePanel::queueFolderSize(const QFileInfo &folder)
{
    const QString path = folder.absoluteFilePath();
    if (!filteredModel_->hasFolderSize(path)) {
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
    if (isNetworkPath(runningFolder_))
        showNetworkProgress(this, folderSizeWatcher_, QStringLiteral("Counting folder size…"));
    folderSizeWatcher_->setFuture(QtConcurrent::run([folder = runningFolder_](QPromise<DirectoryStats> &promise) {
        if (promise.isCanceled())
            return;
        const DirectoryStats stats = scanDirectory(linkTarget(QFileInfo(folder)), [&promise] { return promise.isCanceled(); });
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

    pendingCursorName_.clear();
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

void FilePanel::updateSelectionSummary()
{
    const QList<QFileInfo> marked = markedItems();
    if (marked.isEmpty()) {
        selectionSummary_->clear();
        return;
    }

    qint64 bytes = 0;
    bool counting = false;
    bool incomplete = false;
    for (const QFileInfo &item : marked) {
        if (item.isFile()) {
            bytes += item.size();
        } else if (filteredModel_->hasFolderSize(item.absoluteFilePath())) {
            const auto size = filteredModel_->folderSize(item.absoluteFilePath());
            if (size) {
                bytes += size->bytes;
                incomplete |= size->incomplete;
            } else {
                counting = true;
            }
        }
    }
    QString size = formatByteCount(bytes);
    if (incomplete)
        size.prepend(u'≥');
    QString text = QStringLiteral("%1 selected · %2").arg(marked.size()).arg(size);
    if (counting)
        text.append(QStringLiteral(" (counting…)"));
    selectionSummary_->setText(text);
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
    const bool reverse = header->sortIndicatorSection() == section
        && header->sortIndicatorOrder() == Qt::AscendingOrder;
    view_->sortByColumn(section, reverse ? Qt::DescendingOrder : Qt::AscendingOrder);
}

void FilePanel::setActive(bool active)
{
    QFont font = pathEdit_->font();
    font.setBold(active);
    pathEdit_->setFont(font);
    pathLabel_->setFont(font);
}

QString FilePanel::directory() const
{
    return directory_;
}

QString FilePanel::directoryAtCursor() const
{
    if (view_->currentIndex().data(QFileSystemModel::FileNameRole).toString() == QStringLiteral("..")
        && hasParent(directory_))
        return parentPath(directory_);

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
    if (current.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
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

QList<QFileInfo> FilePanel::markedItems() const
{
    QList<QFileInfo> items;
    for (const QModelIndex &index : view_->selectionModel()->selectedRows()) {
        if (index.parent() == view_->rootIndex() && index.data(QFileSystemModel::FileNameRole).toString() != QStringLiteral(".."))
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

void FilePanel::stepHistory(int direction)
{
    const qsizetype next = historyIndex_ + direction;
    if (next < 0 || next >= history_.size())
        return;
    const QString target = history_.at(next);
    const QString cursor = hasParent(directory_) && parentPath(directory_) == target
        ? directory_.section(u'/', -1) : QStringLiteral("..");
    if (openDirectory(target, cursor, next))
        focusList();
}

bool FilePanel::openDirectory(const QString &path, const QString &cursorName, qsizetype historyDestination)
{
    if (networkListing_)
        networkListing_->cancel();
    const QString enteredPath = QDir::fromNativeSeparators(path);
    const QString absolutePath = QDir::isAbsolutePath(enteredPath)
        ? enteredPath : QDir(directory_).absoluteFilePath(enteredPath);
    const auto readNetwork = [this, path, cursorName, historyDestination](const QString &target) {
        networkListing_ = startTask<DirectorySnapshot>(this, QStringLiteral("Opening network folder…"),
            [target](const auto &canceled) { return readNetworkDirectory(target, canceled); },
            [this, path, cursorName, historyDestination](const DirectorySnapshot &listing) {
                if (listing.path.isEmpty()) {
                    QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Cannot open folder:\n%1").arg(path));
                    return;
                }
                applyDirectory(listing.path, cursorName, historyDestination, &listing.items);
            });
    };
    if (!enteredPath.isEmpty() && isNetworkPath(absolutePath)) {
        readNetwork(absolutePath);
        return true;
    }
    const QFileInfo entry(absolutePath);
    const QString target = linkTarget(entry);
    if (!enteredPath.isEmpty() && isNetworkPath(target)) {
        readNetwork(target);
        return true;
    }
    const QFileInfo folder(target);
    if (enteredPath.isEmpty() || !folder.isDir() || !folder.isReadable()) {
        QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Cannot open folder:\n%1").arg(path));
        return false;
    }

    const QString canonical = entry.isJunction() || entry.isSymLink() ? folder.canonicalFilePath() : QString();
    applyDirectory(QDir::cleanPath(canonical.isEmpty() ? folder.absoluteFilePath() : canonical),
                   cursorName, historyDestination);
    return true;
}

void FilePanel::applyDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                               const QList<QFileInfo> *listing)
{
    const bool changed = directory != directory_;
    if (historyDestination >= 0) {
        historyIndex_ = historyDestination;
        history_[historyIndex_] = directory;
    } else if (historyDestination == resetHistory) {
        history_ = {directory};
        historyIndex_ = 0;
    } else if (changed) {
        history_.resize(historyIndex_ + 1);
        history_.append(directory);
        historyIndex_ = history_.size() - 1;
    }
    if (changed) {
        pendingFolders_.clear();
        runningFolderValid_ = false;
        folderSizeWatcher_->cancel();
    }
    if (changed || listing) {
        directory_ = directory;
        const bool returnToList = searchEdit_->hasFocus();
        closeSearch();
        view_->selectionModel()->clear();
        QModelIndex root;
        if (listing) {
            networkModel_->removeRows(0, networkModel_->rowCount());
            const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
            const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
            const auto add = [this](const QIcon &icon, const QString &name, const QFileInfo &item,
                                    const QString &size) {
                auto *entry = new QStandardItem(icon, name);
                entry->setData(name, QFileSystemModel::FileNameRole);
                entry->setData(item.absoluteFilePath(), QFileSystemModel::FilePathRole);
                entry->setData(QVariant::fromValue(item), FileInfoRole);
                networkModel_->appendRow({entry, new QStandardItem(size), new QStandardItem, new QStandardItem});
            };
            if (hasParent(directory_))
                add({}, QStringLiteral(".."), {}, {});
            for (const QFileInfo &item : *listing) {
                const bool dir = item.isDir();
                add(dir ? folderIcon : fileIcon, item.fileName(), item,
                    dir ? QString() : formatByteCount(item.size()));
            }
            filteredModel_->setFolder(networkModel_, {}, hasParent(directory_), changed);
        } else {
            root = model_->setRootPath(directory_);
            filteredModel_->setFolder(model_, root, hasParent(directory_));
        }
        view_->setRootIndex(filteredModel_->mapFromSource(root));
        pendingCursorName_ = cursorName;
        restoreCursor(listing != nullptr);
        if (returnToList)
            focusList();
    }
    const QString nativePath = QDir::toNativeSeparators(directory_);
    pathLabel_->setText(nativePath);
    pathLabel_->setToolTip(QStringLiteral("Click to edit or copy the path\n%1").arg(nativePath));
    pathEdit_->setText(nativePath);
    pathStack_->setCurrentWidget(pathLabel_);
    updateDriveButtons();
    if (changed)
        emit directoryChanged(directory_);
}

void FilePanel::refreshNetworkDirectory()
{
    if (isNetworkPath(directory_) && (!networkListing_ || !networkListing_->isRunning())) {
        const QFileInfo item = currentItem();
        openDirectory(directory_, item.fileName().isEmpty() ? QStringLiteral("..") : item.fileName());
    }
}

void FilePanel::restoreCursor(bool folderLoaded)
{
    if (pendingCursorName_.isEmpty())
        return;
    const QModelIndex root = view_->rootIndex();
    QModelIndex destination;
    if (pendingCursorName_ == QStringLiteral("..")) {
        const QModelIndex first = filteredModel_->index(0, 0, root);
        if (first.data(QFileSystemModel::FileNameRole).toString() == pendingCursorName_
            || !hasParent(directory_) || folderLoaded)
            destination = first;
    } else {
        for (int row = 0; row < filteredModel_->rowCount(root); ++row) {
            const QModelIndex item = filteredModel_->index(row, 0, root);
            if (item.data(QFileSystemModel::FileNameRole).toString() == pendingCursorName_) {
                destination = item;
                break;
            }
        }
        if (!destination.isValid() && folderLoaded)
            destination = filteredModel_->index(0, 0, root);
    }
    if (!destination.isValid())
        return;
    pendingCursorName_.clear();
    view_->selectionModel()->setCurrentIndex(destination, QItemSelectionModel::NoUpdate);
    view_->scrollTo(destination);
}

void FilePanel::openItem(const QModelIndex &index)
{
    if (index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral("..")) {
        goUp();
        return;
    }
    const QFileInfo entry = filteredModel_->fileInfo(index);
    if (isNetworkPath(entry.absoluteFilePath())) {
        if (entry.isDir() || entry.isJunction()) {
            openDirectory(entry.absoluteFilePath());
        } else {
            startTask<bool>(this, QStringLiteral("Opening network file…"), [entry](const auto &canceled) {
                const QString target = linkTarget(entry);
                return !canceled() && QFileInfo::exists(target) && FilePrograms::openAssociatedFile(target);
            }, [this, entry](bool opened) {
                if (!opened)
                    QMessageBox::warning(this, QStringLiteral("Open file"), QStringLiteral("Cannot open:\n%1").arg(entry.fileName()));
            });
        }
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
    if (!hasParent(directory_))
        return;
    if (openDirectory(parentPath(directory_), directory_.section(u'/', -1)))
        focusList();
}

void FilePanel::editPath()
{
    pathEdit_->setText(pathLabel_->text());
    pathStack_->setCurrentWidget(pathEdit_);
    pathEdit_->setFocus();
    pathEdit_->selectAll();
}

void FilePanel::refreshDriveButtons()
{
    QStringList paths;
    for (const QFileInfo &drive : QDir::drives())
        paths.append(drive.absoluteFilePath());
    if (paths == drives_)
        return;

    for (QToolButton *button : driveButtons_) {
        driveBar_->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    driveButtons_.clear();
    drives_ = paths;

    for (const QString &path : drives_) {
        auto *button = new QToolButton(this);
        const QString text = path.size() == 3 && path.at(1) == u':'
            ? path.left(2) : QDir::toNativeSeparators(path);
        button->setText(text);
        button->setToolTip(QDir::toNativeSeparators(path));
        button->setCheckable(true);
        driveBar_->insertWidget(driveBar_->count() - 1, button);
        driveButtons_.append(button);
        connect(button, &QToolButton::clicked, this, [this, path] {
            emit driveRequested(path);
            updateDriveButtons();
        });
    }
    updateDriveButtons();
}

void FilePanel::updateDriveButtons()
{
    for (qsizetype i = 0; i < drives_.size(); ++i)
        driveButtons_[i]->setChecked(directory_.startsWith(drives_[i], Qt::CaseInsensitive));
}

void FilePanel::showDriveMenu()
{
    refreshDriveButtons();
    QMenu menu(QStringLiteral("Select drive"), this);
    for (qsizetype i = 0; i < drives_.size(); ++i) {
        const QString path = drives_[i];
        QAction *action = menu.addAction(driveButtons_[i]->text());
        action->setCheckable(true);
        action->setChecked(driveButtons_[i]->isChecked());
        connect(action, &QAction::triggered, this, [this, path] { emit driveRequested(path); });
    }
    menu.exec(mapToGlobal(QPoint(9, driveBar_->geometry().bottom() + 1)));
}
