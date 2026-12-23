// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: the window with Qt Widgets, the lighter of Qt's two
// toolkits (the other is Qt Quick).

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStyleHints>
#include <QVBoxLayout>
#include <QWidget>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
    QWidget window;
    window.setWindowTitle("Compare");
    window.resize(640, 420);
    auto *columns = new QHBoxLayout(&window);
    auto *sidebar = new QVBoxLayout;
    auto *button = new QPushButton("New");
    button->setFixedWidth(160);
    button->setStyleSheet("background: #4cc2ff; color: black; border: none; border-radius: 4px; padding: 6px;");
    auto *folders = new QListWidget;
    folders->setFixedWidth(160);
    folders->addItems({"Inbox", "Today", "Projects", "Archive", "Settings"});
    folders->setCurrentRow(0);
    sidebar->addWidget(button);
    sidebar->addWidget(folders);
    auto *content = new QVBoxLayout;
    auto *rows = new QListWidget;
    for (int row = 1; row <= 12; ++row) {
        rows->addItem(QString("Row %1: the same small window in every toolkit").arg(row));
    }
    content->addWidget(new QLabel("Inbox"));
    content->addWidget(rows);
    columns->addLayout(sidebar);
    columns->addLayout(content);
    window.show();
    return QApplication::exec();
}
