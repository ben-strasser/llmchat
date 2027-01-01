// SPDX-License-Identifier: GPL-3.0-or-later
#include "copymenu.h"

#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLabel>
#include <QMenu>

void makeCopyable(QLabel *label)
{
    label->setTextFormat(Qt::PlainText); // the text can come from the server
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(label, &QLabel::customContextMenuRequested, label, [label](const QPoint &pos) {
        const QString selected = label->selectedText();
        const QString all = label->text();
        if (all.isEmpty())
            return;
        QMenu menu(label);
        QAction *copy = menu.addAction(QCoreApplication::translate("CopyMenu", "Copy"),
                                       [selected] { QGuiApplication::clipboard()->setText(selected); });
        copy->setEnabled(!selected.isEmpty());
        menu.addAction(QCoreApplication::translate("CopyMenu", "Copy all"),
                       [all] { QGuiApplication::clipboard()->setText(all); });
        menu.exec(label->mapToGlobal(pos));
    });
}
