#pragma once

#include <QKeyEvent>
#include <QLineEdit>

// Also cover editors created on demand by item delegates and Qt dialogs.
class LineEditSelection final : public QObject
{
    bool eventFilter(QObject *target, QEvent *event) override
    {
        if (event->type() != QEvent::KeyPress)
            return false;
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() != Qt::Key_Left && key->key() != Qt::Key_Right)
            || (key->modifiers() & ~Qt::KeypadModifier))
            return false;

        auto *edit = qobject_cast<QLineEdit *>(target);
        if (!edit || !edit->hasSelectedText())
            return false;
        edit->setCursorPosition(key->key() == Qt::Key_Left ? edit->selectionStart() : edit->selectionEnd());
        key->accept();
        return true;
    }
};
