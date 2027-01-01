#include "PaneIntegration.h"

#include "FilePanel.h"
#include "FileNames.h"
#include "NetworkTask.h"

#include <QApplication>
#include <QDir>
#include <QDrag>
#include <QDropEvent>
#include <QFileSystemModel>
#include <QLabel>
#include <QMessageBox>
#include <QScopeGuard>
#include <QPointer>
#include <QLocale>
#include <QMimeData>
#include <QStorageInfo>
#include <QTimer>
#include <QTreeView>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <wrl/client.h>
#endif

namespace {

#ifdef Q_OS_WIN
using Microsoft::WRL::ComPtr;

// TrackPopupMenu runs its own message loop. Forward owner-draw and submenu
// messages directly to the shell extension while the menu is open.
LRESULT CALLBACK menuProc(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
{
    if (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR) {
        auto *menu = reinterpret_cast<IContextMenu *>(data);
        ComPtr<IContextMenu3> third;
        ComPtr<IContextMenu2> second;
        LRESULT result = 0;
        if (SUCCEEDED(menu->QueryInterface(IID_PPV_ARGS(&third)))) {
            if (third->HandleMenuMsg2(msg, w, l, &result) == S_OK)
                return result;
        } else if (SUCCEEDED(menu->QueryInterface(IID_PPV_ARGS(&second)))
                   && second->HandleMenuMsg(msg, w, l) == S_OK)
            return 0;
    }
    return DefSubclassProc(window, msg, w, l);
}

bool shellMenu(FilePanel *panel, const QList<QFileInfo> &items)
{
    const HWND hwnd = reinterpret_cast<HWND>(panel->window()->winId());
    const auto directory = QDir::toNativeSeparators(panel->directory()).toStdWString();
    ComPtr<IShellFolder> folder;
    ComPtr<IShellFolder> desktop;
    PIDLIST_ABSOLUTE absolute = nullptr;
    if (FAILED(SHGetDesktopFolder(&desktop))
        || FAILED(SHParseDisplayName(directory.c_str(), nullptr, &absolute, 0, nullptr)))
        return false;
    const auto bound = desktop->BindToObject(absolute, nullptr, IID_PPV_ARGS(&folder));
    CoTaskMemFree(absolute);
    if (FAILED(bound))
        return false;

    ComPtr<IContextMenu> menu;
    if (items.isEmpty()) {
        ComPtr<IShellView> view;
        if (FAILED(folder->CreateViewObject(hwnd, IID_PPV_ARGS(&view)))
            || FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&menu))))
            return false;
    } else {
        QList<PCUITEMID_CHILD> children;
        const auto cleanup = qScopeGuard([&] {
            for (auto id : children)
                CoTaskMemFree(const_cast<void *>(static_cast<const void *>(id)));
        });
        for (const auto &item : items) {
            auto name = item.fileName().toStdWString();
            PIDLIST_RELATIVE id = nullptr;
            if (FAILED(folder->ParseDisplayName(hwnd, nullptr, name.data(), nullptr, &id, nullptr)))
                return false;
            children.append(reinterpret_cast<PCUITEMID_CHILD>(id));
        }
        if (FAILED(folder->GetUIObjectOf(hwnd, UINT(children.size()), children.data(),
                                         IID_IContextMenu, nullptr, reinterpret_cast<void **>(menu.GetAddressOf()))))
            return false;
    }
    HMENU popup = CreatePopupMenu();
    if (!popup)
        return false;
    const auto cleanup = qScopeGuard([&] { DestroyMenu(popup); });
    if (FAILED(menu->QueryContextMenu(popup, 0, 1, 0x7fff, CMF_NORMAL | CMF_EXPLORE | CMF_EXTENDEDVERBS)))
        return false;
    POINT point;
    GetCursorPos(&point);
    SetWindowSubclass(hwnd, menuProc, 1, reinterpret_cast<DWORD_PTR>(menu.Get()));
    const auto command = TrackPopupMenuEx(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, hwnd, nullptr);
    RemoveWindowSubclass(hwnd, menuProc, 1);
    if (command) {
        CMINVOKECOMMANDINFOEX info{};
        info.cbSize = sizeof(info);
        info.hwnd = hwnd;
        info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        info.ptInvoke = point;
        info.lpVerb = MAKEINTRESOURCEA(command - 1);
        info.lpVerbW = MAKEINTRESOURCEW(command - 1);
        info.lpDirectoryW = directory.c_str();
        info.nShow = SW_SHOWNORMAL;
        return SUCCEEDED(menu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO *>(&info)));
    }
    return true;
}
#endif

class PaneIntegration final : public QObject
{
public:
    PaneIntegration(FilePanel *panel, QTreeView *view, QLabel *capacity)
        : QObject(panel), panel_(panel), view_(view), capacity_(capacity)
    {
        view->viewport()->setAcceptDrops(true);
        view->viewport()->installEventFilter(this);
        connect(panel, &FilePanel::directoryChanged, this, [this] {
            capacity_->clear();
            if (query_)
                query_->cancel();
            updateSpace();
        });
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] {
            if (!query_)
                updateSpace();
        });
        timer->start(5000);
    }

private:
    void updateSpace()
    {
        const QString path = panel_->directory();
        if (path.isEmpty() || panel_->networkContainer())
            return;
        query_ = startTask<QString>(panel_, {}, [path](const auto &) {
            const auto size = [](qint64 bytes) {
                return QLocale(QLocale::English).formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat);
            };
#ifdef Q_OS_WIN
            if (isNetworkPath(path)) {
                // UNC share roots require the trailing backslash. The first
                // value respects the caller's quota, unlike total free bytes.
                const auto root = path.startsWith(QStringLiteral("//"))
                    ? path.section(u'/', 0, 3) + u'/' : path.left(3);
                const auto native = QDir::toNativeSeparators(root).toStdWString();
                ULARGE_INTEGER available{}, total{};
                if (!GetDiskFreeSpaceExW(native.c_str(), &available, &total, nullptr))
                    return QStringLiteral("Space unavailable");
                if (!total.QuadPart)
                    return QStringLiteral("%1 free").arg(size(available.QuadPart));
                return QStringLiteral("%1 free / %2").arg(size(available.QuadPart), size(total.QuadPart));
            }
#endif
            const QStorageInfo storage(path);
            if (!storage.isReady() || storage.bytesAvailable() < 0 || storage.bytesTotal() <= 0)
                return QString();
            return QStringLiteral("%1 free / %2").arg(size(storage.bytesAvailable()), size(storage.bytesTotal()));
        }, [this, path](const QString &text) {
            if (path == panel_->directory())
                capacity_->setText(text);
        });
    }

    QList<QFileInfo> itemsAt(const QModelIndex &index) const
    {
        if (!index.isValid() || !(index.flags() & Qt::ItemIsSelectable))
            return {};
        if (view_->selectionModel()->isSelected(index))
            return panel_->markedItems();
        return {QFileInfo(index.data(QFileSystemModel::FilePathRole).toString())};
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::MouseButtonPress) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            pressed_ = mouse->position().toPoint();
            dragging_ = !panel_->inArchive() && mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier;
        } else if (event->type() == QEvent::MouseMove && dragging_) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (!(mouse->buttons() & Qt::LeftButton)
                || (mouse->position().toPoint() - pressed_).manhattanLength() < QApplication::startDragDistance())
                return false;
            dragging_ = false;
            QList<QUrl> urls;
            const auto items = itemsAt(view_->indexAt(pressed_).siblingAtColumn(0));
            for (const auto &item : panel_->resultView() ? topLevelItems(items) : items)
                urls.append(QUrl::fromLocalFile(item.absoluteFilePath()));
            if (urls.isEmpty())
                return false;
            // XCB targets can request the payload after exec() returns. Let Qt manage its lifetime.
            auto *drag = new QDrag(view_);
            auto *data = new QMimeData;
            data->setUrls(urls);
            drag->setMimeData(data);
            const bool results = panel_->resultView();
            const auto actions = panel_->fileSystemView() || results ? Qt::CopyAction | Qt::MoveAction : Qt::CopyAction;
            if (drag->exec(actions, Qt::CopyAction) == Qt::MoveAction && results) {
                // External targets may move only part of a selection.
                startTask<QSet<QString>>(panel_, {}, [urls](const auto &stop) {
                    QSet<QString> missing;
                    for (const auto &url : urls) {
                        if (stop())
                            break;
                        if (!QFileInfo::exists(url.toLocalFile()))
                            missing.insert(url.toLocalFile());
                    }
                    return missing;
                }, [panel = panel_](const QSet<QString> &paths) {
                    if (!paths.isEmpty())
                        emit panel->draggedFilesMoved(paths);
                });
            }
            panel_->refreshNetworkDirectory();
            return true;
        } else if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove
                   || event->type() == QEvent::Drop) {
            auto *drop = static_cast<QDropEvent *>(event);
            if (!panel_->fileSystemView() || !drop->mimeData()->hasUrls() || panel_->directory().isEmpty())
                return false;
            const bool move = drop->source() && qobject_cast<QTreeView *>(drop->source()) && drop->modifiers().testFlag(Qt::ShiftModifier);
            const auto action = move ? Qt::MoveAction : Qt::CopyAction;
            if (!(drop->possibleActions() & action))
                return false;
            if (event->type() == QEvent::Drop) {
                QList<QFileInfo> items;
                for (const auto &url : drop->mimeData()->urls()) {
                    if (!url.isLocalFile() || QFileInfo(url.toLocalFile()).fileName().isEmpty())
                        return false;
                    items.append(QFileInfo(url.toLocalFile()));
                }
                if (items.isEmpty())
                    return false;
                emit panel_->filesDropped(items, panel_->directory(), move);
            }
            drop->setDropAction(action);
            drop->accept();
            return true;
#ifdef Q_OS_WIN
        } else if (event->type() == QEvent::ContextMenu) {
            if (!panel_->fileSystemView())
                return true;
            auto *context = static_cast<QContextMenuEvent *>(event);
            const auto index = view_->indexAt(context->pos()).siblingAtColumn(0);
            if (index.isValid())
                view_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
            if (!panel_->directory().isEmpty() && !shellMenu(panel_, itemsAt(index)))
                QMessageBox::warning(panel_, QStringLiteral("Explorer"), QStringLiteral("The shell command is unavailable."));
            panel_->refreshNetworkDirectory();
            return true;
#endif
        }
        return false;
    }

    FilePanel *panel_;
    QTreeView *view_;
    QLabel *capacity_;
    QPointer<QFutureWatcher<QString>> query_;
    QPoint pressed_;
    bool dragging_ = false;
};

}

void installPaneIntegration(FilePanel *panel, QTreeView *view, QLabel *capacity)
{
    new PaneIntegration(panel, view, capacity);
}
