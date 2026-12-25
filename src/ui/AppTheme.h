#pragma once

#include <QColor>
#include <QString>

namespace aquatrack::ui {

// Design tokens. The stylesheet below is generated from these, and the
// hand-painted widgets in ui/common read them directly, so a colour is
// defined once and every surface that uses it stays in step.
//
// Neutral layered greys carry the structure; one blue marks the main action,
// the selected item and links; green, amber and red are for status only.
// There is a dark and a light set. applyTheme() picks one before any widget
// is built (widgets read these as they are constructed), so a change of theme
// shows the next time the app starts.
//
// Scale, used by the sheet and the painted widgets alike:
//   text     11 caption, 12 small, 13 body, 16 heading, 20 title, 28 figure
//   corners  4 marks and tags, 8 controls, 12 cards (or fully round)
//   spacing  4, 8, 12, 16, 24, 32, 40
namespace palette {
inline QColor Canvas{0x0f, 0x12, 0x16};
inline QColor Chrome{0x14, 0x18, 0x1d};
inline QColor Surface{0x18, 0x1c, 0x22};
inline QColor SurfaceRaised{0x21, 0x27, 0x2f};
inline QColor SurfaceHover{0x2a, 0x31, 0x3b};
inline QColor Sunken{0x11, 0x15, 0x1a};
inline QColor Line{0x2c, 0x33, 0x3d};
inline QColor LineSoft{0x22, 0x28, 0x30};
inline QColor LineStrong{0x42, 0x4c, 0x5a};  // a control under the pointer

inline QColor TextPrimary{0xe9, 0xed, 0xf2};
inline QColor TextSecondary{0xb3, 0xbc, 0xc8};
// Captions. At least 4.5:1 on every surface, so small print stays readable.
inline QColor TextDim{0x93, 0x9d, 0xab};
inline QColor TextDisabled{0x5d, 0x67, 0x75};

inline QColor Accent{0x2e, 0x6b, 0xd6};        // fills: white text sits on it
inline QColor AccentHover{0x6e, 0xa3, 0xf5};   // icons, links and thin lines
inline QColor AccentSunken{0x24, 0x58, 0xb4};  // a filled control, hovered or pressed
// Translucent blue for selected rows and the active page.
inline QColor AccentTint{0x2e, 0x6b, 0xd6, 0x3a};
inline QColor OnAccent{0xff, 0xff, 0xff};
// Second series colour for charts: cyan sits beside the blue without
// competing with it.
inline QColor Secondary{0x4c, 0xb8, 0xcc};
inline QColor Success{0x4f, 0xb9, 0x8a};
inline QColor Warning{0xe0, 0xa8, 0x3a};
inline QColor Danger{0xe5, 0x74, 0x6e};

// Footage is shown on black with dark plates over it in both themes: it is
// a picture, not part of the interface around it.
inline const QColor Backdrop{0x05, 0x07, 0x09};
inline const QColor Plate{0x0a, 0x0d, 0x12, 0xd2};
inline const QColor OnPlate{0xff, 0xff, 0xff};
}  // namespace palette

// "dark", "light" or "system" (what Windows is set to). Call before building
// widgets.
void applyTheme(const QString& name);
[[nodiscard]] bool isLightTheme();
// An identity colour (species, track) as text or a thin mark on the
// interface: deepened on the light theme, where the bright ones vanish.
[[nodiscard]] QColor inkFor(const QColor& identity);

// Stable per-track colours. Index by track id; the sequence repeats so a
// long survey never runs out and the same id always paints the same colour.
[[nodiscard]] QColor trackColor(int trackId);

// Per-species colours, indexed by BrackishMOT class id (1..6).
[[nodiscard]] QColor speciesColor(int classId);

// Colour for a species by name, matching the review canvas legend. Names
// outside the BrackishMOT classes fall back to a colour picked by
// `fallbackIndex` so that several such species stay distinguishable.
[[nodiscard]] QColor speciesColorForName(const QString& name, int fallbackIndex);

[[nodiscard]] QString applicationStyleSheet();

}  // namespace aquatrack::ui
