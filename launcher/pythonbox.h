// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's Python that can't start (pythonstart.h), shown: a box, or a panel in a dialog,
// with the plain words, and Python's own text behind "Show Details" (not thrown away: it is what a
// problem report needs).
#pragma once

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>

#include "pythonstart.h"

namespace pystart {

inline QString textFor(const QStringList &py) {
    return text(py.value(0), QCoreApplication::applicationDirPath());
}

// A warning box (Qt's own "Show Details..." button holds Python's text)
inline void showBox(QWidget *parent, const QStringList &py, const QString &details) {
    QMessageBox box(QMessageBox::Warning, "HIRAKU", textFor(py), QMessageBox::Ok, parent);
    box.setDetailedText(details);
    box.exec();
}

// The same as a panel: the words, a button that shows or hides Python's text
inline QWidget *panel(const QStringList &py, const QString &details) {
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    auto *l = new QLabel(textFor(py));
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(l);
    auto *more = new QPushButton(language::tr("PythonStart", "Show details"));   // TR: shows Python's own error text below
    more->setCheckable(true);
    auto *raw = new QPlainTextEdit(details);
    raw->setReadOnly(true);
    raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    raw->hide();
    QObject::connect(more, &QPushButton::toggled, raw, [more, raw](bool on) {
        raw->setVisible(on);
        more->setText(on ? language::tr("PythonStart", "Hide details") : language::tr("PythonStart", "Show details"));
    });
    auto *row = new QHBoxLayout;
    row->addWidget(more);
    row->addStretch(1);
    v->addLayout(row);
    v->addWidget(raw);
    return w;
}

}  // namespace pystart
