#include "FilePanel.h"

#include "DirectoryScan.h"

#include <QDesktopServices>
#include <QCollator>
#include <QDateTime>
#include <QDir>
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
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPromise>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {

QString linkTarget(const QFileInfo &item)
{
    if (item.isJunction())
        return item.junctionTarget();
    if (item.isSymLink())
        return item.symLinkTarget();
    return item.absoluteFilePath();
}

}

class PanelFileModel final : public QSortFilterProxyModel
{
public:
    explicit PanelFileModel(QFileSystemModel *files, QObject *parent)
        : QSortFilterProxyModel(parent), files_(files)
    {
        setSourceModel(files);
        setFilterRole(QFileSystemModel::FileNameRole);
        setFilterCaseSensitivity(Qt::CaseInsensitive);
        names_.setCaseSensitivity(Qt::CaseInsensitive);
        names_.setNumericMode(true);
    }

    void setFolder(const QModelIndex &folder, bool showParent)
    {
        beginFilterChange();
        folder_ = folder;
        sizes_.clear();
        showParent_ = showParent;
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override
    {
        if (role == Qt::DisplayRole && index.column() == 1) {
            const auto size = sizes_.constFind(files_->filePath(mapToSource(index)));
            if (size != sizes_.cend())
                return size.value();
        }
        return QSortFilterProxyModel::data(index, role);
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        auto result = QSortFilterProxyModel::flags(index);
        if (index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
            result &= ~Qt::ItemIsSelectable;
        return result;
    }

    bool hasFolderSize(const QString &path) const { return sizes_.contains(path); }

    void setFolderSize(const QString &path, const QString &size)
    {
        sizes_.insert(path, size);
        const QModelIndex index = mapFromSource(files_->index(path, 1));
        if (index.isValid())
            emit dataChanged(index, index, {Qt::DisplayRole});
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (parent != folder_)
            return true;
        if (files_->fileName(files_->index(row, 0, parent)) == QStringLiteral(".."))
            return showParent_;
        return QSortFilterProxyModel::filterAcceptsRow(row, parent);
    }

    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
    {
        const QString leftName = files_->fileName(left);
        const QString rightName = files_->fileName(right);
        const bool leftIsParent = leftName == QStringLiteral("..");
        const bool rightIsParent = rightName == QStringLiteral("..");
        if (leftIsParent != rightIsParent)
            return sortOrder() == Qt::AscendingOrder ? leftIsParent : rightIsParent;

        if (files_->isDir(left) != files_->isDir(right))
            return files_->isDir(left);
        if (left.column() == 1 && files_->size(left) != files_->size(right))
            return files_->size(left) < files_->size(right);
        if (left.column() == 2) {
            const int comparison = names_.compare(files_->type(left), files_->type(right));
            if (comparison != 0)
                return comparison < 0;
        }
        if (left.column() == 3 && files_->lastModified(left) != files_->lastModified(right))
            return files_->lastModified(left) < files_->lastModified(right);
        return names_.compare(leftName, rightName) < 0;
    }

private:
    QFileSystemModel *files_;
    QHash<QString, QString> sizes_;
    QPersistentModelIndex folder_;
    bool showParent_ = false;
    QCollator names_;
};

FilePanel::FilePanel(const QString &name, QWidget *parent)
    : QWidget(parent),
      pathLabel_(new QLabel(this)),
      pathEdit_(new QLineEdit(this)),
      pathStack_(new QStackedWidget(this)),
      filterEdit_(new QLineEdit(this)),
      upButton_(new QToolButton(this)),
      driveBar_(new QHBoxLayout),
      view_(new QTreeView(this)),
      model_(new QFileSystemModel(this)),
      filteredModel_(new PanelFileModel(model_, this)),
      folderSizeWatcher_(new QFutureWatcher<DirectoryStats>(this))
{
    pathEdit_->setAccessibleName(tr("%1 directory path").arg(name));
    pathLabel_->setAccessibleName(tr("%1 current path").arg(name));
    pathLabel_->setTextFormat(Qt::PlainText);
    pathLabel_->setCursor(Qt::PointingHandCursor);
    pathLabel_->setFocusPolicy(Qt::StrongFocus);
    pathLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pathLabel_->installEventFilter(this);
    pathEdit_->installEventFilter(this);
    pathStack_->addWidget(pathLabel_);
    pathStack_->addWidget(pathEdit_);
    view_->setAccessibleName(name);
    upButton_->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
    upButton_->setToolTip(tr("Parent folder (Backspace)"));
    upButton_->setAccessibleName(tr("Parent folder"));
    filterEdit_->setAccessibleName(tr("%1 file filter").arg(name));
    filterEdit_->setPlaceholderText(tr("Filter files and folders"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->hide();

    auto *navigation = new QHBoxLayout;
    navigation->addWidget(upButton_);
    navigation->addWidget(pathStack_, 1);

    auto *layout = new QVBoxLayout(this);
    driveBar_->addStretch(1);
    layout->addLayout(driveBar_);
    layout->addLayout(navigation);
    layout->addWidget(filterEdit_);
    layout->addWidget(view_, 1);

    model_->setFilter(QDir::AllEntries | QDir::NoDot | QDir::Hidden | QDir::System);
    view_->setModel(filteredModel_);
    view_->installEventFilter(this);
    view_->viewport()->installEventFilter(this);
    filterEdit_->installEventFilter(this);
    view_->setRootIsDecorated(false);
    view_->setItemsExpandable(false);
    view_->setUniformRowHeights(true);
    view_->setAllColumnsShowFocus(true);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSortingEnabled(true);
    view_->sortByColumn(0, Qt::AscendingOrder);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view_->resizeColumnToContents(1);
    view_->resizeColumnToContents(2);
    view_->setColumnWidth(3, 145);

    connect(pathEdit_, &QLineEdit::returnPressed, this, [this] {
        if (openDirectory(pathEdit_->text()))
            focusList();
    });
    connect(upButton_, &QToolButton::clicked, this, &FilePanel::goUp);
    connect(view_, &QTreeView::activated, this, &FilePanel::openItem);
    connect(filterEdit_, &QLineEdit::textChanged, this, [this](const QString &text) {
        filteredModel_->setFilterFixedString(text);
        updateFilterSelection();
    });
    connect(filterEdit_, &QLineEdit::returnPressed, this, [this] {
        if (view_->currentIndex().isValid())
            openItem(view_->currentIndex());
    });
    connect(filteredModel_, &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex &parent) {
        if (parent != view_->rootIndex())
            return;
        if (!filterEdit_->isHidden() && !view_->currentIndex().isValid())
            updateFilterSelection();
        else
            restoreCursor(false);
    });
    connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString &path) {
        if (QDir::cleanPath(path) == directory_)
            restoreCursor(true);
    });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::selectionChanged);
    connect(view_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, &FilePanel::currentItemChanged);
    connect(folderSizeWatcher_, &QFutureWatcher<DirectoryStats>::finished, this, [this] {
        if (runningFolderValid_ && !folderSizeWatcher_->isCanceled()
            && folderSizeWatcher_->future().resultCount() != 0) {
            const DirectoryStats stats = folderSizeWatcher_->result();
            QString size = QLocale().formattedDataSize(stats.bytes);
            if (stats.incomplete)
                size.prepend(u'≥');
            filteredModel_->setFolderSize(runningFolder_, size);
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
        if (object == view_ || object == filterEdit_) {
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
                    filterEdit_->setText(text);
                    filterEdit_->show();
                    filterEdit_->setFocus();
                    updateFilterSelection();
                    return true;
                }
                if (object == view_ && !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                    emit commandTextEntered(text);
                    return true;
                }
            }
        }
        if (object == filterEdit_ && key->key() == Qt::Key_Escape) {
            closeFilter();
            focusList();
            return true;
        }
    }
    return QWidget::eventFilter(object, event);
}

bool FilePanel::handleSelectionKey(const QKeyEvent *key)
{
    const bool up = key->key() == Qt::Key_Up;
    const bool down = key->key() == Qt::Key_Down;
    if ((up || down) && key->modifiers() == Qt::ShiftModifier) {
        pendingCursorName_.clear();
        return false;
    }
    if (key->modifiers() != Qt::NoModifier)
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

    const QFileInfo item = currentItem();
    if ((insert || space) && !item.filePath().isEmpty()) {
        selection->select(current, QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
        if (space && (item.isDir() || item.isJunction()))
            queueFolderSize(item);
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
        filteredModel_->setFolderSize(path, QStringLiteral("?"));
        pendingFolders_.enqueue(path);
        startFolderSize();
    }
}

void FilePanel::startFolderSize()
{
    if (!runningFolder_.isEmpty() || pendingFolders_.isEmpty())
        return;

    runningFolder_ = pendingFolders_.dequeue();
    runningFolderValid_ = true;
    const QString path = linkTarget(QFileInfo(runningFolder_));
    folderSizeWatcher_->setFuture(QtConcurrent::run([path](QPromise<DirectoryStats> &promise) {
        if (promise.isCanceled())
            return;
        const DirectoryStats stats = scanDirectory(path, [&promise] { return promise.isCanceled(); });
        if (!promise.isCanceled())
            promise.addResult(stats);
    }));
}

void FilePanel::updateFilterSelection()
{
    pendingCursorName_.clear();
    const QModelIndex root = view_->rootIndex();
    auto index = filteredModel_->index(0, 0, root);
    if (index.data(QFileSystemModel::FileNameRole).toString() == QStringLiteral(".."))
        index = filteredModel_->index(1, 0, root);

    view_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (index.isValid())
        view_->scrollTo(index);
}

void FilePanel::closeFilter()
{
    filterEdit_->hide();
    filterEdit_->clear();
}

void FilePanel::focusList()
{
    view_->setFocus();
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

QFileInfo FilePanel::currentItem() const
{
    const QModelIndex current = view_->currentIndex();
    if (!current.isValid() || current.parent() != view_->rootIndex())
        return {};
    const QModelIndex source = filteredModel_->mapToSource(current);
    if (model_->fileName(source) == QStringLiteral(".."))
        return {};
    return model_->fileInfo(source);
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
        const QModelIndex source = filteredModel_->mapToSource(index);
        if (index.parent() == view_->rootIndex() && model_->fileName(source) != QStringLiteral(".."))
            items.append(model_->fileInfo(source));
    }
    return items;
}

bool FilePanel::openDirectory(const QString &path, const QString &cursorName)
{
    const QString enteredPath = QDir::fromNativeSeparators(path);
    const QString absolutePath = QDir::isAbsolutePath(enteredPath)
        ? enteredPath : QDir(directory_).absoluteFilePath(enteredPath);
    const QFileInfo entry(absolutePath);
    const QFileInfo folder(linkTarget(entry));
    if (enteredPath.isEmpty() || !folder.isDir() || !folder.isReadable()) {
        QMessageBox::warning(this, tr("Open folder"), tr("Cannot open folder:\n%1").arg(path));
        return false;
    }

    const QString canonical = entry.isJunction() || entry.isSymLink() ? folder.canonicalFilePath() : QString();
    const QString directory = QDir::cleanPath(canonical.isEmpty() ? folder.absoluteFilePath() : canonical);
    const bool changed = directory != directory_;
    if (changed) {
        pendingFolders_.clear();
        runningFolderValid_ = false;
        folderSizeWatcher_->cancel();
        directory_ = directory;
        const bool returnToList = filterEdit_->hasFocus();
        closeFilter();
        view_->selectionModel()->clear();
        const QModelIndex root = model_->setRootPath(directory_);
        filteredModel_->setFolder(root, !QDir(directory_).isRoot());
        view_->setRootIndex(filteredModel_->mapFromSource(root));
        pendingCursorName_ = cursorName;
        restoreCursor(false);
        if (returnToList)
            focusList();
    }
    const QString nativePath = QDir::toNativeSeparators(directory_);
    pathLabel_->setText(nativePath);
    pathLabel_->setToolTip(tr("Click to edit or copy the path\n%1").arg(nativePath));
    pathEdit_->setText(nativePath);
    pathStack_->setCurrentWidget(pathLabel_);
    upButton_->setEnabled(!QDir(directory_).isRoot());
    updateDriveButtons();
    if (changed)
        emit directoryChanged(directory_);
    return true;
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
            || QDir(directory_).isRoot() || folderLoaded)
            destination = first;
    } else {
        const QModelIndex source = model_->index(QDir(directory_).filePath(pendingCursorName_));
        destination = filteredModel_->mapFromSource(source);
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
    const QModelIndex source = filteredModel_->mapToSource(index);
    if (model_->fileName(source) == QStringLiteral("..")) {
        goUp();
        return;
    }
    const QFileInfo entry = model_->fileInfo(source);
    const QFileInfo item(linkTarget(entry));
    if (item.isDir()) {
        openDirectory(entry.absoluteFilePath());
    } else if (!item.exists() || !QDesktopServices::openUrl(QUrl::fromLocalFile(item.absoluteFilePath()))) {
        QMessageBox::warning(this, tr("Open file"), tr("Cannot open:\n%1").arg(model_->fileName(source)));
    }
}

void FilePanel::goUp()
{
    QDir parent(directory_);
    const QString child = parent.dirName();
    if (parent.cdUp() && openDirectory(parent.absolutePath(), child))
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
    QMenu menu(tr("Select drive"), this);
    for (qsizetype i = 0; i < drives_.size(); ++i) {
        const QString path = drives_[i];
        QAction *action = menu.addAction(driveButtons_[i]->text());
        action->setCheckable(true);
        action->setChecked(driveButtons_[i]->isChecked());
        connect(action, &QAction::triggered, this, [this, path] { emit driveRequested(path); });
    }
    menu.exec(mapToGlobal(QPoint(9, driveBar_->geometry().bottom() + 1)));
}
