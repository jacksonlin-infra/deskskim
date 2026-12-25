// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "ProductTheme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QStyle>
#include <QVBoxLayout>

// Dropping files is offered only where it was tried on a real desktop.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
inline constexpr bool kFileDrops = true;
#else
inline constexpr bool kFileDrops = false;
#endif

inline void repolish(QWidget *widget)
{
  widget->style()->unpolish(widget);
  widget->style()->polish(widget);
  widget->update();
}

// A style sheet can only dot such a thin line, so the dashes are painted here.
class FileDeviceCard final : public QFrame
{
public:
  using QFrame::QFrame;

protected:
  void paintEvent(QPaintEvent *event) override
  {
    QFrame::paintEvent(event);
    if (property("dropReady").toBool())
      return;
    // A device that can take files now has a solid outline; one that is offline or not allowed, a dashed one.
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen outline(deskskim::product::themeColor(u"line-strong"), 1);
    if (!property("receives").toBool()) {
      outline.setDashPattern({3, 2});
      outline.setCapStyle(Qt::FlatCap);
    }
    painter.setPen(outline);
    painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 9, 9);
  }
};

// One line for a file name of any length. The middle gives way, so the extension stays readable.
class FileNameLabel final : public QLabel
{
public:
  FileNameLabel(const QString &text, QWidget *parent, const char *style) : QLabel(text, parent)
  {
    setTextFormat(Qt::PlainText);
    setObjectName(QLatin1String(style));
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  }

  QSize minimumSizeHint() const override
  {
    return {0, QLabel::minimumSizeHint().height()};
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine,
                     fontMetrics().elidedText(text(), Qt::ElideMiddle, contentsRect().width()));
  }
};

// One file on its way: name, what is happening, how far it got, and what can be done about it.
class TransferRow final : public QFrame
{
public:
  explicit TransferRow(QWidget *parent) : QFrame(parent)
  {
    setObjectName(QStringLiteral("settingsLine"));
    auto *line = new QHBoxLayout(this);
    line->setContentsMargins(16, 12, 16, 12);
    line->setSpacing(16);
    auto *labels = new QVBoxLayout;
    labels->setSpacing(1);
    m_name = new FileNameLabel({}, this, "itemTitle");
    m_details = new QLabel(this);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setWordWrap(true);
    m_details->setObjectName(QStringLiteral("description"));
    labels->addWidget(m_name);
    labels->addWidget(m_details);
    line->addLayout(labels, 1);
    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("fileTransferProgress"));
    m_progress->setTextVisible(false);
    m_progress->setRange(0, 1000);
    line->addWidget(m_progress);
    m_actions = new QHBoxLayout;
    m_actions->setSpacing(8);
    line->addLayout(m_actions);
  }

  void setFile(const QString &name, const QString &details)
  {
    if (m_name->text() != name) {
      m_name->setText(name);
      m_name->setToolTip(name);
    }
    m_details->setText(details);
  }

  void setProgress(bool visible, int permille = 0)
  {
    m_progress->setVisible(visible);
    m_progress->setValue(permille);
  }

  // A rule separates this row from the one above.
  void setDivided(bool divided)
  {
    if (property("divided").toBool() == divided)
      return;
    setProperty("divided", divided);
    repolish(this);
  }

  QHBoxLayout *actions() const { return m_actions; }
  QProgressBar *progress() const { return m_progress; }

private:
  QLabel *m_name, *m_details;
  QProgressBar *m_progress;
  QHBoxLayout *m_actions;
};
