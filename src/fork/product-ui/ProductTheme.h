// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Settings.h"

#include <QColor>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QStyleHints>
#include <QSvgRenderer>

#include <array>

// The one place for product colors and line icons. Style sheets write @token.
// Keep the values in step with tools/omarchy/product_theme.py.
namespace deskskim::product {
inline const auto kAppearance = QStringLiteral("deskskimProduct/appearance"); // empty (system), light or dark

struct ThemeColor
{
  QLatin1StringView name;
  QRgb light;
  QRgb dark;
};

inline constexpr std::array kThemeColors{
    ThemeColor{QLatin1StringView("rail"), 0xfff6f9ff, 0xff11171d},
    ThemeColor{QLatin1StringView("ground"), 0xffffffff, 0xff171e25},
    ThemeColor{QLatin1StringView("panel"), 0xffffffff, 0xff1f2830},
    ThemeColor{QLatin1StringView("fill"), 0xffeff5ff, 0xff171e25},
    ThemeColor{QLatin1StringView("line"), 0xffdfe8f6, 0xff303b45},
    ThemeColor{QLatin1StringView("line-strong"), 0xffb4c5e0, 0xff4a5864},
    ThemeColor{QLatin1StringView("ink"), 0xff14203a, 0xffe8edf1},
    ThemeColor{QLatin1StringView("soft"), 0xff4c5d7d, 0xff9fadb9},
    ThemeColor{QLatin1StringView("disabled"), 0xff6b7894, 0xff7d8b98},
    ThemeColor{QLatin1StringView("accent"), 0xff4636f0, 0xff9d94ff},
    ThemeColor{QLatin1StringView("accent-strong"), 0xff3325cc, 0xffb9b3ff},
    ThemeColor{QLatin1StringView("accent-soft"), 0xffbdb7ff, 0xff4b468f},
    ThemeColor{QLatin1StringView("accent-ink"), 0xffffffff, 0xff14112f},
    ThemeColor{QLatin1StringView("accent-wash"), 0xffeaebff, 0xff2b2a4d},
    ThemeColor{QLatin1StringView("live"), 0xff007a52, 0xff4fd0a6},
    ThemeColor{QLatin1StringView("live-fill"), 0xff10bf83, 0xff4fd0a6},
    ThemeColor{QLatin1StringView("live-wash"), 0xffd5f9e8, 0xff16382f},
    ThemeColor{QLatin1StringView("warn"), 0xff8f5200, 0xfff0b45f},
    ThemeColor{QLatin1StringView("warn-wash"), 0xfffff1d1, 0xff3a2d18},
    ThemeColor{QLatin1StringView("bad"), 0xffc22f20, 0xffff8d7e},
    ThemeColor{QLatin1StringView("desk"), 0xffe2f1ff, 0xff131a20},
    ThemeColor{QLatin1StringView("dot"), 0xffb9d8f7, 0xff2b363f},
    ThemeColor{QLatin1StringView("off"), 0xff8c9bb8, 0xff6b7985},
};

inline bool darkTheme()
{
  const auto choice = Settings::value(kAppearance).toString();
  if (choice == QLatin1StringView("light") || choice == QLatin1StringView("dark"))
    return choice == QLatin1StringView("dark");
  return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

// Native parts such as title bars, scroll bars and file dialogs follow the same choice.
inline void applyAppearance()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
  const auto choice = Settings::value(kAppearance).toString();
  if (choice.isEmpty())
    QGuiApplication::styleHints()->unsetColorScheme();
  else
    QGuiApplication::styleHints()->setColorScheme(choice == QLatin1StringView("dark") ? Qt::ColorScheme::Dark
                                                                                    : Qt::ColorScheme::Light);
#endif
}

inline QColor themeColor(QStringView name)
{
  for (const auto &color : kThemeColors)
    if (name == color.name)
      return QColor::fromRgb(darkTheme() ? color.dark : color.light);
  Q_ASSERT_X(false, "themeColor", "unknown color token");
  return {};
}

inline QString themed(const QString &styleSheet)
{
  static const QRegularExpression token(QStringLiteral("@([a-z]+(?:-[a-z]+)*)"));
  QString result;
  qsizetype from = 0;
  for (auto matches = token.globalMatch(styleSheet); matches.hasNext();) {
    const auto match = matches.next();
    result += QStringView(styleSheet).mid(from, match.capturedStart() - from);
    result += themeColor(match.capturedView(1)).name();
    from = match.capturedEnd();
  }
  return result + QStringView(styleSheet).mid(from);
}

namespace glyph {
inline constexpr auto devices = R"(<rect x="2" y="3.5" width="10" height="7.5" rx="1.2"/><rect x="8" y="9" width="10" height="7.5" rx="1.2"/>)";
inline constexpr auto host = R"(<rect x="3" y="3" width="14" height="9" rx="1.2"/><path d="M5 16.5h7M15 15.5h.01"/>)";
inline constexpr auto files = R"(<path d="M3 15.5v-10A1.5 1.5 0 0 1 4.5 4H8l2 2.2h5.5A1.5 1.5 0 0 1 17 7.7v7.8z"/>)";
inline constexpr auto keys = R"(<rect x="2" y="5" width="16" height="10.5" rx="1.5"/><path d="M5.5 8.5h.01M8.5 8.5h.01M11.5 8.5h.01M14.5 8.5h.01M6.5 12h7"/>)";
inline constexpr auto settings = R"(<path d="M3 6h7M14 6h3M3 14h3M10 14h7"/><circle cx="12" cy="6" r="2"/><circle cx="8" cy="14" r="2"/>)";
inline constexpr auto microphone = R"(<rect x="7.5" y="2.5" width="5" height="9" rx="2.5"/><path d="M4.5 9.5a5.5 5.5 0 0 0 11 0M10 15v2.5"/>)";
inline constexpr auto speaker = R"(<path d="M5.5 7.5v5H9l5 4v-13l-5 4z"/>)";
inline constexpr auto playing = R"(<path d="M2 8v4h3l4 3.5v-11L5 8zM12 7.5a3.5 3.5 0 0 1 0 5M14.5 5a7 7 0 0 1 0 10"/>)";
inline constexpr auto pointer = R"(<path d="M5 3.5 15.5 10l-4.7 1.2L8.4 16z"/>)";
inline constexpr auto yes = R"(<path d="m4.5 10.5 3.5 3.5 7.5-8"/>)";
inline constexpr auto no = R"(<circle cx="10" cy="10" r="6.5"/><path d="m5.5 14.5 9-9"/>)";
inline constexpr auto fold = R"(<path d="m5 7.5 5 5 5-5"/>)";
inline constexpr auto unfold = R"(<path d="m5 12.5 5-5 5 5"/>)";
inline constexpr auto plus = R"(<path d="M10 4v12M4 10h12"/>)";
}

inline QPixmap glyphPixmap(const char *shape, const QColor &color, int size, qreal scale = qApp->devicePixelRatio())
{
  auto svg = QStringLiteral(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 20 20" fill="none" stroke="%1" )"
                            R"(stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">%2</svg>)")
                 .arg(color.name(), QLatin1StringView(shape)).toUtf8();
  QPixmap pixmap(QSize(size, size) * scale);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  QSvgRenderer(svg).render(&painter);
  painter.end();
  pixmap.setDevicePixelRatio(scale);
  return pixmap;
}

// Push buttons put a fixed, narrow gap after the icon, so the gap is part of the icon.
inline QIcon glyphIcon(const char *shape, const QColor &color, const QColor &checked, int size, int gap)
{
  const auto draw = [&](const QColor &ink, qreal scale) {
    QPixmap wide(QSize(size + gap, size) * scale);
    wide.setDevicePixelRatio(scale);
    wide.fill(Qt::transparent);
    QPainter(&wide).drawPixmap(0, 0, glyphPixmap(shape, ink, size, scale));
    return wide;
  };
  QIcon icon;
  for (const qreal scale : {1., 2., 3.}) {
    icon.addPixmap(draw(color, scale));
    if (checked.isValid())
      icon.addPixmap(draw(checked, scale), QIcon::Normal, QIcon::On);
  }
  return icon;
}
} // namespace deskskim::product
