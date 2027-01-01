#include "ServerDialog.h"

#include "LinuxNetwork.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

namespace {

struct LoginFields
{
    explicit LoginFields(QFormLayout *form)
        : user(new QLineEdit), domain(new QLineEdit), password(new QLineEdit),
          save(new QCheckBox(QStringLiteral("Save user name and password")))
    {
        password->setEchoMode(QLineEdit::Password);
        domain->setPlaceholderText(QStringLiteral("Optional"));
        save->setToolTip(QStringLiteral("The desktop keyring stores the password."));
        form->addRow(QStringLiteral("User name:"), user);
        form->addRow(QStringLiteral("Domain:"), domain);
        form->addRow(QStringLiteral("Password:"), password);
        form->addRow({}, save);
    }

    void show(const QString &userName, const QString &domainName)
    {
        user->setText(userName);
        domain->setText(domainName);
        password->clear();
    }

    ServerLogin login() const
    {
        return {user->text().trimmed(), domain->text().trimmed(), password->text(), save->isChecked()};
    }

    QLineEdit *user;
    QLineEdit *domain;
    QLineEdit *password;
    QCheckBox *save;
};

QDialogButtonBox *connectButtons(QDialog *dialog)
{
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Connect"));
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return buttons;
}

}

QString askServerConnection(QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Connect to server"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("Previous connections")));
    auto *previous = new QHBoxLayout;
    auto *list = new QListWidget;
    list->setAccessibleName(QStringLiteral("Previous connections"));
    auto *remove = new QPushButton(QStringLiteral("Remove"));
    remove->setToolTip(QStringLiteral("Remove the selected connection from this list (Delete)"));
    remove->setAutoDefault(false);
    previous->addWidget(list, 1);
    previous->addWidget(remove, 0, Qt::AlignTop);
    layout->addLayout(previous, 1);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    auto *address = new QLineEdit;
    address->setPlaceholderText(QStringLiteral("server or server/share"));
    form->addRow(QStringLiteral("Server:"), address);
    LoginFields fields(form);
    fields.password->setPlaceholderText(QStringLiteral("Leave empty to use a saved password or guest access"));
    layout->addLayout(form);
    auto *buttons = connectButtons(&dialog);
    layout->addWidget(buttons);

    for (const auto &item : LinuxNetwork::savedConnections()) {
        auto *row = new QListWidgetItem(item.user.isEmpty() ? item.address
            : QStringLiteral("%1 (%2)").arg(item.address, item.user), list);
        row->setData(Qt::UserRole, item.address);
        row->setData(Qt::UserRole + 1, item.user);
        row->setData(Qt::UserRole + 2, item.domain);
    }
    const auto select = [&] {
        const auto *row = list->currentItem();
        remove->setEnabled(row);
        if (!row)
            return;
        address->setText(row->data(Qt::UserRole).toString());
        fields.show(row->data(Qt::UserRole + 1).toString(), row->data(Qt::UserRole + 2).toString());
    };
    QObject::connect(list, &QListWidget::currentItemChanged, &dialog, select);
    const auto removeCurrent = [&] {
        const auto *row = list->currentItem();
        if (!row)
            return;
        LinuxNetwork::removeConnection(row->data(Qt::UserRole).toString());
        address->clear();
        fields.show({}, {});
        delete row;
        select();
    };
    QObject::connect(remove, &QPushButton::clicked, &dialog, removeCurrent);
    QObject::connect(new QShortcut(QKeySequence(Qt::Key_Delete), list, nullptr, nullptr, Qt::WidgetShortcut),
                     &QShortcut::activated, &dialog, removeCurrent);

    QString path;
    const auto accept = [&] {
        path = LinuxNetwork::addressPath(address->text());
        if (path.isEmpty()) {
            QMessageBox::warning(&dialog, dialog.windowTitle(),
                                 QStringLiteral("Enter a server name or address, optionally followed by a share."));
            address->setFocus();
            return;
        }
        const auto login = fields.login();
        const QString server = path.section(u'/', 2, 2);
        const QString share = path.section(u'/', 3, 3);
        // An empty password keeps a login that already works in this session.
        if (!login.user.isEmpty()
            && (!login.password.isEmpty() || LinuxNetwork::knownLogin(server, share).user != login.user))
            LinuxNetwork::setLogin(server, share, login);
        dialog.accept();
    };
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, accept);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, accept);
    if (list->count())
        list->setCurrentRow(0);
    else
        select();
    (list->count() ? static_cast<QWidget *>(list) : address)->setFocus();
    dialog.resize(500, 380);
    return dialog.exec() == QDialog::Accepted ? path : QString();
}

bool askServerLogin(QWidget *parent, const QString &server, const QString &share, const QString &reason)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Log in to server"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *message = new QLabel(QStringLiteral("//%1\n%2").arg(share.isEmpty() ? server : server + u'/' + share, reason));
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    layout->addWidget(message);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    LoginFields fields(form);
    const auto known = LinuxNetwork::knownLogin(server, share);
    fields.show(known.user.isEmpty() ? qEnvironmentVariable("USER") : known.user, known.domain);
    layout->addLayout(form);
    auto *buttons = connectButtons(&dialog);
    layout->addWidget(buttons);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    const auto validate = [&] {
        ok->setEnabled(!fields.user->text().trimmed().isEmpty() && !fields.password->text().isEmpty());
    };
    QObject::connect(fields.user, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(fields.password, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    validate();
    fields.password->setFocus();
    dialog.resize(440, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return false;
    LinuxNetwork::setLogin(server, share, fields.login());
    return true;
}
