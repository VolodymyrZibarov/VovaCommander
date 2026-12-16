#include "CommandLine.h"

#include <QDir>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QTextCursor>
#include <QVBoxLayout>

CommandLine::CommandLine(QWidget *parent)
    : QWidget(parent),
      input_(new QLineEdit(this)),
      output_(new QPlainTextEdit(this)),
      run_(new QPushButton(tr("Run"), this)),
      outputToggle_(new QPushButton(tr("Show output"), this))
{
    input_->setAccessibleName(tr("Command line"));
    input_->setPlaceholderText(tr("Command in active folder"));
    output_->setAccessibleName(tr("Command output"));
    output_->setReadOnly(true);
    output_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    output_->setLineWrapMode(QPlainTextEdit::NoWrap);
    output_->setMaximumBlockCount(2000);
    output_->setMaximumHeight(170);
    output_->hide();
    outputToggle_->hide();
    run_->setEnabled(false);

    auto *row = new QHBoxLayout;
    row->addWidget(input_, 1);
    row->addWidget(run_);
    row->addWidget(outputToggle_);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(9, 0, 9, 6);
    layout->addWidget(output_);
    layout->addLayout(row);

    connect(input_, &QLineEdit::textChanged, this, [this] {
        run_->setEnabled(process_.state() == QProcess::NotRunning && !input_->text().trimmed().isEmpty());
    });
    connect(input_, &QLineEdit::returnPressed, this, &CommandLine::runRequested);
    connect(run_, &QPushButton::clicked, this, &CommandLine::runRequested);
    connect(outputToggle_, &QPushButton::clicked, this, [this] {
        const bool show = output_->isHidden();
        output_->setVisible(show);
        outputToggle_->setText(show ? tr("Hide output") : tr("Show output"));
    });

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &CommandLine::returnToPanelRequested);

    process_.setProcessChannelMode(QProcess::MergedChannels);
    process_.setStandardInputFile(QProcess::nullDevice());
    connect(&process_, &QProcess::readyReadStandardOutput, this, &CommandLine::readOutput);
    connect(&process_, &QProcess::stateChanged, this, [this](QProcess::ProcessState state) {
        run_->setEnabled(state == QProcess::NotRunning && !input_->text().trimmed().isEmpty());
    });
    connect(&process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        readOutput();
        if (status == QProcess::CrashExit)
            output_->appendPlainText(tr("Command stopped unexpectedly."));
        else
            output_->appendPlainText(tr("Exit code %1").arg(exitCode));
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            output_->appendPlainText(tr("Could not start the shell. %1").arg(process_.errorString()));
    });
}

void CommandLine::typeText(const QString &text)
{
    input_->setFocus();
    input_->insert(text);
}

void CommandLine::execute(const QString &directory)
{
    const QString command = input_->text();
    if (command.trimmed().isEmpty() || process_.state() != QProcess::NotRunning)
        return;

    output_->setPlainText(QDir::toNativeSeparators(directory) + QStringLiteral("> ") + command + u'\n');
    output_->show();
    outputToggle_->setText(tr("Hide output"));
    outputToggle_->show();

#ifdef Q_OS_WIN
    if (QDir::fromNativeSeparators(directory).startsWith(QStringLiteral("//"))) {
        output_->appendPlainText(tr("Open the network folder through a mapped drive to run commands there."));
        return;
    }
#endif

    input_->clear();
    input_->setFocus();
    decoder_.resetState();
    process_.setWorkingDirectory(directory);
#ifdef Q_OS_WIN
    const QString defaultShell = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")))
                                     .filePath(QStringLiteral("System32/cmd.exe"));
    process_.setNativeArguments(QStringLiteral("/d /a /s /c \"") + command + u'"');
    process_.start(qEnvironmentVariable("ComSpec", defaultShell));
#else
    process_.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), command});
#endif
}

void CommandLine::readOutput()
{
    const QString text = decoder_(process_.readAllStandardOutput());
    QTextCursor cursor(output_->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    output_->moveCursor(QTextCursor::End);
}
