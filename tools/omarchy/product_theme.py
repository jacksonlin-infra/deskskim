"""Colors, style sheet and line icons of the DeskSkim window.

The values mirror src/fork/product-ui/ProductTheme.h, so that Omarchy looks like the other systems. Style sheets write @token; nothing else names a color.
"""

import re

import cairo
from gi.repository import Gdk, Gio, Gsk, Gtk


COLORS = {
    "rail": ("#f6f9ff", "#11171d"),
    "ground": ("#ffffff", "#171e25"),
    "panel": ("#ffffff", "#1f2830"),
    "fill": ("#eff5ff", "#171e25"),
    "line": ("#dfe8f6", "#303b45"),
    "line-strong": ("#b4c5e0", "#4a5864"),
    "ink": ("#14203a", "#e8edf1"),
    "soft": ("#4c5d7d", "#9fadb9"),
    "disabled": ("#6b7894", "#7d8b98"),
    "accent": ("#4636f0", "#9d94ff"),
    "accent-strong": ("#3325cc", "#b9b3ff"),
    "accent-ink": ("#ffffff", "#14112f"),
    "accent-wash": ("#eaebff", "#2b2a4d"),
    "live": ("#007a52", "#4fd0a6"),
    "live-fill": ("#10bf83", "#4fd0a6"),
    "warn": ("#8f5200", "#f0b45f"),
    "warn-wash": ("#fff1d1", "#3a2d18"),
    "bad": ("#c22f20", "#ff8d7e"),
    "desk": ("#e2f1ff", "#131a20"),
    "off": ("#8c9bb8", "#6b7985"),
}

STYLE = """
.deskskim-product { background: @ground; color: @ink; font-size: 13px; }
.deskskim-product label { text-shadow: none; }
.deskskim-product label:disabled { color: @disabled; }
.deskskim-product label selection { background: @accent-wash; color: @accent-strong; }
.deskskim-product .soft { color: @soft; }
.deskskim-product .warn { color: @warn; }
.deskskim-product .live { color: @live; }
.deskskim-product .off { color: @off; }
.deskskim-product .item-title { font-weight: 600; }
.deskskim-product .page-title { font-size: 19px; font-weight: 600; }
.deskskim-product .section-title { font-size: 14px; font-weight: 600; }
.deskskim-product .brand { font-size: 15px; font-weight: 600; }
.deskskim-product separator { background: @line; min-height: 1px; min-width: 1px; }

.deskskim-product button {
  background: @panel; color: @ink; border: 1px solid @line-strong; border-radius: 7px;
  padding: 5px 13px; min-height: 20px; min-width: 0; font-weight: 400; box-shadow: none; text-shadow: none;
}
.deskskim-product button:hover { background: @accent-wash; border-color: @accent; }
.deskskim-product button:disabled { background: @panel; color: @disabled; border-color: @line; }
.deskskim-product button.primary { background: @accent; color: @accent-ink; border-color: @accent; font-weight: 600; }
.deskskim-product button.primary:hover { background: @accent-strong; }
.deskskim-product button.primary:disabled { background: @panel; color: @disabled; border-color: @line; }
.deskskim-product menubutton.primary > button { background: @accent; color: @accent-ink; border-color: @accent; font-weight: 600; }
.deskskim-product menubutton.primary > button:hover { background: @accent-strong; }
.deskskim-product button.danger { color: @bad; }
.deskskim-product button.danger:disabled { color: @disabled; }
.deskskim-product button.text-link { background: transparent; color: @accent; border-color: transparent; padding: 5px 7px; }
.deskskim-product button.text-link:hover { background: @accent-wash; }
.deskskim-product button.text-link:disabled { background: transparent; color: @disabled; }
.deskskim-product button.inline { padding: 0; min-height: 0; border-radius: 3px; }
.deskskim-product button:focus-visible, .deskskim-product switch:focus-visible {
  outline: 2px solid @accent; outline-offset: 1px;
}

.deskskim-product .sidebar { background: @rail; border-right: 1px solid @line; padding: 17px 10px 12px; }
.deskskim-product .sidebar.narrow { padding: 17px 8px 12px; }
.deskskim-product button.nav {
  background: transparent; border-color: transparent; padding: 0 9px; min-height: 34px; color: @ink;
}
.deskskim-product button.nav.section { min-height: 31px; padding: 0 9px; border-radius: 6px; color: @soft; }
.deskskim-product button.nav:hover { background: @fill; }
.deskskim-product button.nav:checked { background: @accent-wash; color: @accent; font-weight: 600; }
.deskskim-product .badge {
  background: @accent; color: @accent-ink; border-radius: 9px; font-size: 11px; min-width: 18px; min-height: 18px;
}
.deskskim-product .identity { padding: 10px 4px 10px 10px; }
.deskskim-product .settings-navigation { padding: 17px 0 20px 20px; }
.deskskim-product .chrome { background: @panel; border-bottom: 1px solid @line; padding: 9px 20px; min-height: 36px; }
.deskskim-product .page { padding: 17px 20px 24px; }
.deskskim-product .dot { background: @off; border-radius: 4px; min-width: 8px; min-height: 8px; }
.deskskim-product .dot.live { background: @live-fill; }
.deskskim-product .dot.warn { background: @warn; }

.deskskim-product .card { background: @panel; border: 1px solid @line; border-radius: 9px; }
.deskskim-product .line, .deskskim-product .transfer { padding: 12px 16px; min-height: 32px; }
.deskskim-product .line:not(:first-child), .deskskim-product .transfer.below { border-top: 1px solid @line; }
.deskskim-product .event { padding: 0 15px; min-height: 36px; }
.deskskim-product .event:not(:first-child) { border-top: 1px solid @line; }
.deskskim-product .permission-grid { padding: 15px 16px; }
.deskskim-product .notice { background: @warn-wash; color: @ink; border-radius: 9px; padding: 11px 14px; }
.deskskim-product .apply-bar { background: @panel; border-top: 1px solid @line; padding: 10px 20px; }
.deskskim-product .keycap {
  background: @fill; border: 1px solid @line-strong; border-bottom-width: 2px; border-radius: 5px;
  font-size: 12px; min-width: 10px; padding: 2px 7px;
}
.deskskim-product .recorder { color: @accent; }
.deskskim-product .pairing-block {
  background: @fill; border-radius: 8px; padding: 12px 0; font-family: monospace; font-size: 22px;
  font-weight: 600; letter-spacing: 2px;
}
.deskskim-product .sheet { background: @panel; padding: 22px; }
.deskskim-product .info-box { background: @fill; border-radius: 8px; padding: 12px 14px; }
.deskskim-product .address { font-size: 21px; font-weight: 600; }
.deskskim-product .drop-zone { background: @fill; border: 1px dashed @line-strong; border-radius: 9px; }
.deskskim-product .drop-zone.drop-ready { background: @accent-wash; border: 1px solid @accent; }
.deskskim-product .log { background: @panel; border: 1px solid @line-strong; border-radius: 6px; padding: 10px; }

.deskskim-product .file-card { background: @panel; border: 1px solid @line-strong; border-radius: 9px; padding: 13px; }
.deskskim-product .file-card > box > label { line-height: 20px; }
.deskskim-product .file-card.unavailable { border-style: dashed; }
.deskskim-product .file-card.drop-ready { background: @accent-wash; border-color: @accent; }
.deskskim-product flowboxchild { padding: 0; border-radius: 9px; background: none; }
.deskskim-product progressbar trough { background: @line; border: none; border-radius: 3px; min-height: 6px; min-width: 0; }
.deskskim-product progressbar progress { background: @accent; border: none; border-radius: 3px; min-height: 6px; margin: 0; }

.deskskim-product .choice { background: @panel; border: 1px solid @line-strong; border-radius: 7px; }
.deskskim-product .choice button { border: none; border-radius: 0; padding: 0 11px; min-height: 30px; }
.deskskim-product .choice button:not(:first-child) { border-left: 1px solid @line; }
.deskskim-product .choice button:first-child { border-top-left-radius: 6px; border-bottom-left-radius: 6px; }
.deskskim-product .choice button:last-child { border-top-right-radius: 6px; border-bottom-right-radius: 6px; }
.deskskim-product .choice button:checked { background: @accent-wash; color: @accent; font-weight: 600; }

.deskskim-product switch {
  background: @off; border: none; border-radius: 11px; padding: 3px; min-width: 32px; min-height: 16px; box-shadow: none;
}
.deskskim-product switch:checked { background: @accent; }
.deskskim-product switch:disabled { opacity: 0.4; }
.deskskim-product switch > slider {
  background: white; border: none; border-radius: 8px; box-shadow: none; margin: 0;
  min-width: 16px; min-height: 16px;
}
.deskskim-product switch > image { color: transparent; }

.deskskim-product entry {
  background: @panel; color: @ink; border: 1px solid @line-strong; border-radius: 7px; padding: 0 9px;
  min-height: 30px; box-shadow: none; outline: none;
}
.deskskim-product entry:focus-within { border-color: @accent; }
.deskskim-product entry:disabled { color: @disabled; }
.deskskim-product entry > text > placeholder { color: @disabled; }
.deskskim-product entry > text > selection { background: @accent-wash; color: @accent-strong; }

.deskskim-product dropdown > button { padding: 0 9px; min-height: 30px; }
.deskskim-product dropdown arrow { color: @off; }
.deskskim-product popover > contents {
  background: @panel; color: @ink; border: 1px solid @line-strong; border-radius: 7px; padding: 4px;
  box-shadow: 0 4px 14px rgba(0, 0, 0, 0.14);
}
.deskskim-product popover listview { background: transparent; color: @ink; }
.deskskim-product popover listview > row { border-radius: 4px; padding: 4px 8px; min-height: 22px; outline: none; }
.deskskim-product popover listview > row:hover, .deskskim-product popover listview > row:selected {
  background: @accent-wash; color: @accent-strong;
}
.deskskim-product popover button { background: transparent; border: none; border-radius: 4px; padding: 4px 10px; }
.deskskim-product popover button:hover { background: @accent-wash; color: @accent-strong; }

.deskskim-product scale { padding: 0; min-height: 20px; }
.deskskim-product scale > trough { background: @line-strong; border: none; border-radius: 2px; min-height: 4px; }
.deskskim-product scale > trough > highlight { background: @accent; border: none; border-radius: 2px; min-height: 4px; margin: 0; }
.deskskim-product scale > trough > slider {
  background: @panel; border: 1px solid @line-strong; border-radius: 7px; box-shadow: none;
  min-width: 12px; min-height: 12px; margin: -5px;
}
.deskskim-product scale:hover > trough > slider, .deskskim-product scale:focus-within > trough > slider { border-color: @accent; }
"""


def _rect(x, y, width, height, r):
    return (f"M{x + r} {y}h{width - 2 * r}a{r} {r} 0 0 1 {r} {r}v{height - 2 * r}a{r} {r} 0 0 1 {-r} {r}"
            f"h{2 * r - width}a{r} {r} 0 0 1 {-r} {-r}v{2 * r - height}a{r} {r} 0 0 1 {r} {-r}z")


def _circle(x, y, r):
    return f"M{x - r} {y}a{r} {r} 0 1 0 {2 * r} 0a{r} {r} 0 1 0 {-2 * r} 0z"


# 20 x 20 line drawings, the same ones as in ProductTheme.h.
GLYPHS = {
    "devices": _rect(2, 3.5, 10, 7.5, 1.2) + _rect(8, 9, 10, 7.5, 1.2),
    "files": "M3 15.5v-10A1.5 1.5 0 0 1 4.5 4H8l2 2.2h5.5A1.5 1.5 0 0 1 17 7.7v7.8z",
    "settings": "M3 6h7M14 6h3M3 14h3M10 14h7" + _circle(12, 6, 2) + _circle(8, 14, 2),
    "yes": "m4.5 10.5 3.5 3.5 7.5-8",
    "no": _circle(10, 10, 6.5) + "M5.5 14.5l9-9",
    "fold": "m5 7.5 5 5 5-5",
    "unfold": "m5 12.5 5-5 5 5",
}


class Glyph(Gtk.DrawingArea):
    """A line icon in the text color of its place in the style sheet."""

    def __init__(self, name, size=18):
        super().__init__(content_width=size, content_height=size, valign=Gtk.Align.CENTER)
        self.name = name
        self.size = size
        self.set_draw_func(self.draw)

    def show(self, name):
        if name != self.name:
            self.name = name
            self.queue_draw()

    def draw(self, _area, cr, _width, _height):
        ink = self.get_color()
        cr.scale(self.size / 20, self.size / 20)
        Gsk.Path.parse(GLYPHS[self.name]).to_cairo(cr)
        cr.set_source_rgb(ink.red, ink.green, ink.blue)
        cr.set_line_width(1.5)
        cr.set_line_cap(cairo.LineCap.ROUND)
        cr.set_line_join(cairo.LineJoin.ROUND)
        cr.stroke()


class Theme:
    """Follows the system or the chosen appearance, and restyles open windows when it changes."""

    def __init__(self):
        self.appearance = ""
        self.dark = False
        self.provider = None
        self.listeners = []
        source = Gio.SettingsSchemaSource.get_default()
        schema = source and source.lookup("org.gnome.desktop.interface", True)
        self.system = Gio.Settings.new("org.gnome.desktop.interface") if schema and schema.has_key("color-scheme") else None
        if self.system:
            self.system.connect("changed::color-scheme", lambda *_: self.apply(self.appearance))

    def system_is_dark(self):
        return bool(self.system) and self.system.get_string("color-scheme") == "prefer-dark"

    def hex(self, name):
        return COLORS[name][self.dark]

    def rgb(self, name):
        value = self.hex(name)
        return tuple(int(value[index:index + 2], 16) / 255 for index in (1, 3, 5))

    def style_sheet(self):
        return re.sub(r"@([a-z]+(?:-[a-z]+)*)", lambda match: self.hex(match[1]), STYLE)

    def apply(self, appearance):
        self.appearance = appearance if appearance in ("light", "dark") else ""
        self.dark = self.system_is_dark() if not self.appearance else self.appearance == "dark"
        # File pickers and scroll bars follow the same choice.
        settings = Gtk.Settings.get_default()
        if settings.find_property("gtk-interface-color-scheme"):
            settings.set_property("gtk-interface-color-scheme",
                                  Gtk.InterfaceColorScheme.DARK if self.dark else Gtk.InterfaceColorScheme.LIGHT)
        else:
            settings.set_property("gtk-application-prefer-dark-theme", self.dark)
        # Left to itself, GTK cuts off the outer strokes of small Chinese text on the GPU at scale 1.
        if settings.find_property("gtk-font-rendering"):
            settings.set_property("gtk-font-rendering", Gtk.FontRendering.MANUAL)
        if self.provider is None:
            self.provider = Gtk.CssProvider()
            # Above the user's own GTK style sheet, which themes may fill with their colors.
            Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), self.provider,
                                                      Gtk.STYLE_PROVIDER_PRIORITY_USER + 1)
        if hasattr(self.provider, "load_from_string"):
            self.provider.load_from_string(self.style_sheet())
        else:
            self.provider.load_from_data(self.style_sheet().encode())
        for listener in list(self.listeners):
            listener()


theme = Theme()
