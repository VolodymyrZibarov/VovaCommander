#include "FilePanel.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileSystemModel>
#include <QFont>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QShortcut>
#include <QStyle>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

FilePanel::FilePanel(const QString &name, QWidget *parent)
    : QWidget(parent),
      pathEdit_(new QLineEdit(this)),
      upButton_(new QToolButton(this)),
      drivesButton_(new QToolButton(this)),
      view_(new QTreeView(this)),
      model_(new QFileSystemModel(this))
{
    pathEdit_->setAccessibleName(tr("%1 directory path").arg(name));
    view_->setAccessibleName(name);
    upButton_->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
    upButton_->setToolTip(tr("Parent folder (Backspace)"));
    upButton_->setAccessibleName(tr("Parent folder"));
    drivesButton_->setText(tr("Drives"));

    auto *navigation = new QHBoxLayout;
    navigation->addWidget(drivesButton_);
    navigation->addWidget(upButton_);
    navigation->addWidget(pathEdit_, 1);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(navigation);
    layout->addWidget(view_);

    model_->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    view_->setModel(model_);
    view_->installEventFilter(this);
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
    connect(drivesButton_, &QToolButton::clicked, this, &FilePanel::showDrives);
    connect(view_, &QTreeView::activated, this, &FilePanel::openItem);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &FilePanel::selectionChanged);
    auto *parentShortcut = new QShortcut(QKeySequence(Qt::Key_Backspace), view_);
    parentShortcut->setContext(Qt::WidgetShortcut);
    connect(parentShortcut, &QShortcut::activated, this, &FilePanel::goUp);

    openDirectory(QDir::homePath());
}

bool FilePanel::eventFilter(QObject *object, QEvent *event)
{
    if (object == view_ && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const QString text = key->text();
        const auto modifiers = key->modifiers();
        if (!(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            && !text.isEmpty() && text.front().isPrint() && !text.front().isSpace()) {
            emit commandTextEntered(text);
            return true;
        }
    }
    return QWidget::eventFilter(object, event);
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
}

QString FilePanel::directory() const
{
    return directory_;
}

QList<QFileInfo> FilePanel::selectedItems() const
{
    QList<QFileInfo> items;
    for (const QModelIndex &index : view_->selectionModel()->selectedRows()) {
        if (index.parent() == view_->rootIndex())
            items.append(model_->fileInfo(index));
    }
    return items;
}

bool FilePanel::openDirectory(const QString &path)
{
    const QString enteredPath = QDir::fromNativeSeparators(path);
    const QString absolutePath = QDir::isAbsolutePath(enteredPath)
        ? enteredPath : QDir(directory_).absoluteFilePath(enteredPath);
    const QFileInfo folder(absolutePath);
    if (enteredPath.isEmpty() || !folder.isDir() || !folder.isReadable()) {
        QMessageBox::warning(this, tr("Open folder"), tr("Cannot open folder:\n%1").arg(path));
        return false;
    }

    const QString directory = QDir::cleanPath(folder.absoluteFilePath());
    if (directory != directory_) {
        directory_ = directory;
        view_->selectionModel()->clear();
        view_->setRootIndex(model_->setRootPath(directory_));
    }
    pathEdit_->setText(QDir::toNativeSeparators(directory_));
    upButton_->setEnabled(!QDir(directory_).isRoot());
    return true;
}

void FilePanel::openItem(const QModelIndex &index)
{
    const QFileInfo item = model_->fileInfo(index);
    if (item.isDir()) {
        openDirectory(item.absoluteFilePath());
    } else if (!QDesktopServices::openUrl(QUrl::fromLocalFile(item.absoluteFilePath()))) {
        QMessageBox::warning(this, tr("Open file"), tr("Cannot open:\n%1").arg(item.fileName()));
    }
}

void FilePanel::goUp()
{
    QDir parent(directory_);
    if (parent.cdUp() && openDirectory(parent.absolutePath()))
        focusList();
}

void FilePanel::showDrives()
{
    QMenu menu(this);
    for (const QFileInfo &drive : QDir::drives()) {
        const QString path = drive.absoluteFilePath();
        QAction *action = menu.addAction(QDir::toNativeSeparators(path));
        connect(action, &QAction::triggered, this, [this, path] {
            if (openDirectory(path))
                focusList();
        });
    }
    menu.exec(drivesButton_->mapToGlobal(QPoint(0, drivesButton_->height())));
}
