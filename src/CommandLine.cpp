#include "CommandLine.h"

#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QShortcut>

CommandLine::CommandLine(QWidget *parent)
    : QWidget(parent), input_(new QLineEdit(this)), run_(new QPushButton(tr("Run"), this))
{
    input_->setAccessibleName(tr("Command line"));
    input_->setPlaceholderText(tr("Command in active folder"));
    run_->setEnabled(false);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(9, 0, 9, 6);
    layout->addWidget(input_, 1);
    layout->addWidget(run_);

    connect(input_, &QLineEdit::textChanged, this, [this](const QString &text) {
        run_->setEnabled(!text.trimmed().isEmpty());
    });
    const auto submit = [this] {
        if (run_->isEnabled())
            emit runRequested(input_->text());
    };
    connect(input_, &QLineEdit::returnPressed, this, submit);
    connect(run_, &QPushButton::clicked, this, submit);

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &CommandLine::returnToPanelRequested);
}

void CommandLine::typeText(const QString &text)
{
    input_->setFocus();
    input_->insert(text);
}

void CommandLine::acceptCommand()
{
    input_->clear();
    input_->setFocus();
}
