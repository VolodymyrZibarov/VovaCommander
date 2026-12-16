#include "CommanderWindow.h"

#include "FilePanel.h"

#include <QApplication>
#include <QKeySequence>
#include <QShortcut>
#include <QSplitter>

CommanderWindow::CommanderWindow()
    : leftPanel_(new FilePanel(tr("Left pane"), this)),
      rightPanel_(new FilePanel(tr("Right pane"), this))
{
    setWindowTitle(QStringLiteral("VovaCommander"));
    resize(1100, 640);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftPanel_);
    splitter->addWidget(rightPanel_);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    setCentralWidget(splitter);

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (!now)
            return;
        if (leftPanel_->isAncestorOf(now))
            setActivePanel(leftPanel_);
        else if (rightPanel_->isAncestorOf(now))
            setActivePanel(rightPanel_);
    });

    auto switchPanel = [this] {
        setActivePanel(activePanel_ == leftPanel_ ? rightPanel_ : leftPanel_);
        focusActivePanel();
    };
    new QShortcut(QKeySequence(Qt::Key_Tab), this, switchPanel);
    new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Backtab), this, switchPanel);
    setActivePanel(leftPanel_);
}

void CommanderWindow::focusActivePanel()
{
    activePanel_->focusList();
}

void CommanderWindow::setActivePanel(FilePanel *panel)
{
    activePanel_ = panel;
    leftPanel_->setActive(panel == leftPanel_);
    rightPanel_->setActive(panel == rightPanel_);
}
