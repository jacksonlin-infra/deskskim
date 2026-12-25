// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QDialog>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace deskskim::product {
inline QLabel *text(const QString &value, QWidget *parent, const char *style = nullptr)
{
  auto *label = new QLabel(value, parent);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  if (style)
    label->setObjectName(QString::fromLatin1(style));
  return label;
}

// Dialogs share one frame: a heading, the content, and the answers at the bottom right.
class Sheet : public QDialog
{
public:
  Sheet(QWidget *parent, const QString &title, const QString &heading = {}) : QDialog(parent)
  {
    setWindowTitle(title);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(22, 22, 22, 22);
    outer->setSpacing(14);
    titles = new QVBoxLayout;
    titles->setSpacing(4);
    this->heading = text(heading.isEmpty() ? title : heading, this, "pageTitle");
    titles->addWidget(this->heading);
    outer->addLayout(titles);
    body = new QVBoxLayout;
    body->setSpacing(14);
    outer->addLayout(body);
    answers = new QHBoxLayout;
    answers->setSpacing(8);
    answers->setContentsMargins(0, 6, 0, 0);
    answers->addStretch();
    outer->addLayout(answers);
    setFixedWidth(470);
  }

  QPushButton *answer(const QString &title, bool primary = false)
  {
    auto *result = new QPushButton(title, this);
    if (primary)
      result->setObjectName(QStringLiteral("primary"));
    result->setAutoDefault(primary);
    result->setDefault(primary);
    answers->addWidget(result);
    return result;
  }

  QLabel *heading;
  QVBoxLayout *titles; // a line below the heading goes here
  QVBoxLayout *body;
  QHBoxLayout *answers;

protected:
  // Wrapped text makes the natural height a guess, so take the real one.
  bool event(QEvent *event) override
  {
    const bool handled = QDialog::event(event);
    if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show)
      setFixedHeight(layout()->hasHeightForWidth() ? layout()->heightForWidth(width()) : layout()->sizeHint().height());
    return handled;
  }
};
} // namespace deskskim::product
