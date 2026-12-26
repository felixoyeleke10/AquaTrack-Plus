#include "ui/AppTheme.h"

#include "data/BrackishMotSequence.h"

#include <QApplication>
#include <QHash>
#include <QPalette>
#include <QStyleHints>

#include <algorithm>

// The sheet's check mark and arrow (src/ui/assets). They sit in a static
// library, so they must be registered by hand, from outside any namespace.
static void initialiseAssets()
{
    Q_INIT_RESOURCE(ui);
}

namespace aquatrack::ui {
namespace {

// The sheet is authored with @token names rather than literal hex so the
// palette stays the single source of truth for both the stylesheet and the
// hand-painted widgets in ui/common.
QString resolveTokens(QString sheet)
{
    const QHash<QString, QColor> tokens{
        {QStringLiteral("@canvas"), palette::Canvas},
        {QStringLiteral("@chrome"), palette::Chrome},
        {QStringLiteral("@surfaceRaised"), palette::SurfaceRaised},
        {QStringLiteral("@surfaceHover"), palette::SurfaceHover},
        {QStringLiteral("@accentTint"), palette::AccentTint},
        {QStringLiteral("@secondary"), palette::Secondary},
        {QStringLiteral("@surface"), palette::Surface},
        {QStringLiteral("@sunken"), palette::Sunken},
        {QStringLiteral("@lineSoft"), palette::LineSoft},
        {QStringLiteral("@line"), palette::Line},
        {QStringLiteral("@lineStrong"), palette::LineStrong},
        {QStringLiteral("@disabled"), palette::TextDisabled},
        {QStringLiteral("@onAccent"), palette::OnAccent},
        {QStringLiteral("@plate"), palette::Plate},
        {QStringLiteral("@textSecondary"), palette::TextSecondary},
        {QStringLiteral("@textDim"), palette::TextDim},
        {QStringLiteral("@text"), palette::TextPrimary},
        {QStringLiteral("@accentHover"), palette::AccentHover},
        {QStringLiteral("@accentSunken"), palette::AccentSunken},
        {QStringLiteral("@accent"), palette::Accent},
        {QStringLiteral("@success"), palette::Success},
        {QStringLiteral("@warning"), palette::Warning},
        {QStringLiteral("@danger"), palette::Danger},
    };
    // Longest name first, so @surfaceRaised is not clipped by @surface.
    auto names = tokens.keys();
    std::sort(names.begin(), names.end(),
              [](const QString& left, const QString& right) { return left.size() > right.size(); });
    for (const auto& name : names) {
        const QColor colour = tokens.value(name);
        // Translucent tokens become rgba(), which Qt style sheets understand.
        sheet.replace(name, colour.alpha() == 255
                                ? colour.name(QColor::HexRgb)
                                : QStringLiteral("rgba(%1, %2, %3, %4)")
                                      .arg(colour.red())
                                      .arg(colour.green())
                                      .arg(colour.blue())
                                      .arg(colour.alpha()));
    }
    return sheet;
}

}  // namespace

namespace {
bool g_light = false;
}

bool isLightTheme()
{
    return g_light;
}

void applyTheme(const QString& name)
{
    g_light = name == QLatin1String("light") ||
              (name == QLatin1String("system") && qGuiApp &&
               qGuiApp->styleHints()->colorScheme() == Qt::ColorScheme::Light);
    using namespace palette;
    struct Pair {
        QColor* token;
        QColor dark;
        QColor light;
    };
    static const Pair pairs[] = {
        {&Canvas, Canvas, QColor(0xf3, 0xf5, 0xf8)},
        {&Chrome, Chrome, QColor(0xff, 0xff, 0xff)},
        {&Surface, Surface, QColor(0xff, 0xff, 0xff)},
        {&SurfaceRaised, SurfaceRaised, QColor(0xf4, 0xf6, 0xf9)},
        {&SurfaceHover, SurfaceHover, QColor(0xe8, 0xec, 0xf2)},
        {&Sunken, Sunken, QColor(0xfa, 0xfb, 0xfc)},
        {&Line, Line, QColor(0xd3, 0xd9, 0xe1)},
        {&LineSoft, LineSoft, QColor(0xe4, 0xe8, 0xed)},
        {&LineStrong, LineStrong, QColor(0xa9, 0xb3, 0xc0)},
        {&TextPrimary, TextPrimary, QColor(0x17, 0x1f, 0x2a)},
        {&TextSecondary, TextSecondary, QColor(0x41, 0x4d, 0x5e)},
        {&TextDim, TextDim, QColor(0x5b, 0x67, 0x78)},
        {&TextDisabled, TextDisabled, QColor(0x9a, 0xa4, 0xb1)},
        {&Accent, Accent, QColor(0x1f, 0x5f, 0xcc)},
        {&AccentHover, AccentHover, QColor(0x1c, 0x55, 0xb8)},
        {&AccentSunken, AccentSunken, QColor(0x18, 0x4b, 0xa3)},
        {&AccentTint, AccentTint, QColor(0x1f, 0x5f, 0xcc, 0x20)},
        {&OnAccent, OnAccent, QColor(0xff, 0xff, 0xff)},
        {&Secondary, Secondary, QColor(0x0e, 0x74, 0x90)},
        {&Success, Success, QColor(0x12, 0x73, 0x4c)},
        {&Warning, Warning, QColor(0x8a, 0x5a, 0x00)},
        {&Danger, Danger, QColor(0xb4, 0x2c, 0x2c)},
    };
    for (const auto& pair : pairs)
        *pair.token = g_light ? pair.light : pair.dark;

    // What the style sheet does not reach (native-drawn parts of dialogs).
    QPalette colours;
    colours.setColor(QPalette::Window, Canvas);
    colours.setColor(QPalette::WindowText, TextPrimary);
    colours.setColor(QPalette::Base, Sunken);
    colours.setColor(QPalette::AlternateBase, Surface);
    colours.setColor(QPalette::Text, TextPrimary);
    colours.setColor(QPalette::Button, SurfaceRaised);
    colours.setColor(QPalette::ButtonText, TextPrimary);
    colours.setColor(QPalette::ToolTipBase, SurfaceRaised);
    colours.setColor(QPalette::ToolTipText, TextPrimary);
    colours.setColor(QPalette::PlaceholderText, TextDim);
    colours.setColor(QPalette::Highlight, Accent);
    colours.setColor(QPalette::HighlightedText, OnAccent);
    colours.setColor(QPalette::Link, AccentHover);
    colours.setColor(QPalette::Disabled, QPalette::Text, TextDisabled);
    colours.setColor(QPalette::Disabled, QPalette::ButtonText, TextDisabled);
    if (qApp)
        qApp->setPalette(colours);
}

QColor inkFor(const QColor& identity)
{
    if (!g_light)
        return identity;
    float h = 0, s = 0, l = 0;
    identity.getHslF(&h, &s, &l);
    return QColor::fromHslF(h, s, std::min(l, 0.33F));
}

QColor trackColor(int trackId)
{
    static const QVector<QColor> wheel{
        QColor(0xf0, 0x50, 0x9b), QColor(0x4f, 0xd8, 0xf0), QColor(0xf5, 0xd9, 0x49),
        QColor(0x7e, 0xd9, 0x57), QColor(0xff, 0x9f, 0x45), QColor(0xa7, 0x8b, 0xfa),
        QColor(0x2e, 0x9b, 0xf0), QColor(0xff, 0x7a, 0x7a),
    };
    if (trackId < 0)
        trackId = -trackId;
    return wheel.at(trackId % wheel.size());
}

QColor speciesColor(int classId)
{
    const QVector<QColor> byClass{
        palette::TextDim,          // 0 unknown
        QColor(0xf5, 0xd9, 0x49),  // 1 fish
        QColor(0xff, 0x9f, 0x45),  // 2 crab
        QColor(0xa7, 0x8b, 0xfa),  // 3 shrimp
        QColor(0x7e, 0xd9, 0x57),  // 4 starfish
        QColor(0x4f, 0xd8, 0xf0),  // 5 small fish
        QColor(0xf0, 0x50, 0x9b),  // 6 jellyfish
    };
    return classId >= 0 && classId < byClass.size() ? byClass.at(classId) : palette::TextDim;
}

QColor speciesColorForName(const QString& name, int fallbackIndex)
{
    const int classId = aquatrack::BrackishMotSequence::classIdForName(name);
    if (classId > 0 || name == aquatrack::BrackishMotSequence::className(0))
        return speciesColor(classId);
    return trackColor(fallbackIndex);
}

QString applicationStyleSheet()
{
    initialiseAssets();
    return resolveTokens(QStringLiteral(R"SHEET(
QMainWindow, QWidget {
    background: @canvas;
    color: @text;
    font-family: "Segoe UI Variable Text", "Segoe UI", "Inter", sans-serif;
    font-size: 13px;
}
QLabel { background: transparent; }
QToolTip {
    background: @surfaceRaised; color: @text;
    border: 1px solid @line; border-radius: 8px; padding: 6px 9px;
}

/* ---- Structure ------------------------------------------------------- */
QFrame[role="chrome"] { background: @chrome; border: none; border-bottom: 1px solid @lineSoft; }
QFrame[role="card"]     { background: @surface; border: 1px solid @line; border-radius: 12px; }
QFrame[role="cardFlat"] { background: @surface; border: 1px solid @lineSoft; border-radius: 8px; }
QFrame[role="toast"]    { background: @surfaceRaised; border: 1px solid @lineStrong; border-radius: 12px; }
QFrame[role="popup"]    { background: @surface; border: 1px solid @lineStrong; border-radius: 8px; }
QFrame[role="bulk"]     { background: @accentTint; border: 1px solid @accent; border-radius: 8px; }
QFrame[role="inset"]    { background: @sunken; border: 1px solid @lineSoft; border-radius: 8px; }
QFrame[role="alert"]    { background: @surface; border: 1px solid @warning; border-radius: 12px; }
QFrame[role="divider"]  { background: @lineSoft; border: none; max-height: 1px; min-height: 1px; }
/* Layout-only containers inside cards; without this a plain QWidget paints
   the canvas colour and shows up as a dark band. */
QWidget[role="bare"]    { background: transparent; }

/* ---- Type scale ------------------------------------------------------ */
QProgressBar#retrainBar { background: @surfaceRaised; border: none; border-radius: 3px; }
QProgressBar#retrainBar::chunk { background: @accent; border-radius: 3px; }
QLabel[type="display"]  { font-size: 28px; font-weight: 700; color: @text; }
QLabel[type="title"]    { font-size: 20px; font-weight: 600; color: @text; }
QLabel[type="subtitle"] { font-size: 16px; font-weight: 600; color: @text; }
QLabel[type="body"]     { font-size: 13px; color: @text; }
QLabel[type="small"]    { font-size: 12px; color: @textSecondary; }
QLabel[type="dim"]      { font-size: 12px; color: @textDim; }
QLabel[type="label"]    { font-size: 12px; font-weight: 600; color: @textSecondary; }
QLabel[type="stat"]     { font-size: 20px; font-weight: 700; color: @text; }
QLabel[type="metric"]   { font-size: 28px; font-weight: 600; color: @text; }
QLabel[type="mono"]     { font-family: "Cascadia Mono", "Consolas", monospace; font-size: 12px; color: @textSecondary; }

/* ---- Buttons --------------------------------------------------------- */
QPushButton {
    background: @surfaceRaised; border: 1px solid @line; border-radius: 8px;
    padding: 7px 14px; color: @text; font-size: 13px;
}
QPushButton:hover    { background: @surfaceHover; border-color: @lineStrong; }
QPushButton:pressed  { background: @surface; }
QPushButton:checked  { background: @accentTint; border-color: @accent; }
/* Where the keyboard is. */
QPushButton:focus, QToolButton:focus, QCheckBox:focus { border-color: @accentHover; outline: none; }
QPushButton:disabled { background: @sunken; color: @disabled; border-color: @lineSoft; }
/* A button that opens a list of choices: the arrow sits centred on the right. */
/* Right rail: Detect & track and its detector as one split button. */
QLabel#reviewTitle { font-size: 16px; }
QLabel[role="reviewTitle"] { font-size: 13px; font-weight: 600; color: @text; }
#detectCapsule {
    background: @accent;
    border: 1px solid @accent; border-radius: 8px;
}
#detectCapsule:disabled { background: @sunken; border-color: @lineSoft; }
#detectCapsuleDivider { background: rgba(255, 255, 255, 64); border: none; }
#detectCapsuleDivider:disabled { background: @lineSoft; }
QPushButton#analyzeMedia {
    background: transparent; border: none; border-radius: 0;
    border-top-left-radius: 8px; border-bottom-left-radius: 8px;
    padding: 7px 6px; color: @onAccent; font-weight: 600;
}
QPushButton#analyzeMedia:hover   { background: rgba(255, 255, 255, 24); }
QPushButton#analyzeMedia:pressed { background: rgba(255, 255, 255, 34); }
QPushButton#analyzeMedia:disabled { background: transparent; color: @disabled; }
QPushButton#detectorPicker {
    background: transparent; border: none; padding: 0;
    font-size: 12px; font-weight: 500;
}

QPushButton[role="primary"] {
    background: @accent;
    border: 1px solid @accent; color: @onAccent; font-weight: 600;
}
QPushButton[role="primary"]:hover {
    background: @accentSunken;
    border-color: @accentSunken;
}
QPushButton[role="primary"]:pressed  { background: @accentSunken; border-color: @accentSunken; }
QPushButton[role="primary"]:disabled { background: @surfaceRaised; border-color: @surfaceRaised; color: @disabled; }

QPushButton[role="ghost"] {
    background: transparent; border: 1px solid transparent; color: @textSecondary; padding: 6px 10px;
}
QPushButton[role="ghost"]:hover { background: @surfaceRaised; color: @text; }


/* Dock and title-bar icon buttons; the active page is a blue pill. */
QPushButton[role="nav"], QPushButton[role="tool"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 0;
}
QPushButton[role="nav"]:hover, QPushButton[role="tool"]:hover {
    background: @surfaceRaised; border-color: @line;
}
QPushButton[role="nav"]:pressed, QPushButton[role="tool"]:pressed { background: @surface; }
QPushButton[role="navActive"], QPushButton[role="toolActive"] {
    background: @accentTint; border: 1px solid @accent; border-radius: 8px; padding: 0;
}

/* Project chip in the header. */
QPushButton[role="projectChip"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px;
    padding: 0 12px; color: @textPrimary; font-size: 13px; font-weight: 600;
}
QPushButton[role="projectChip"][empty="true"] { color: @textDim; }
QPushButton[role="projectChip"]:hover { background: @surfaceHover; }
QPushButton[role="projectChip"]:pressed { background: @surface; }
QPushButton[role="projectChip"]:focus { border-color: @accentHover; }

/* Window caption controls: flat, full height, square like Windows 11. */
QPushButton[role="caption"], QPushButton[role="captionClose"] {
    background: transparent; border: none; border-radius: 0; padding: 0; margin: 0;
}
QPushButton[role="caption"]:hover       { background: @surfaceHover; }
QPushButton[role="caption"]:pressed     { background: @surfaceRaised; }
QPushButton[role="captionClose"]:hover   { background: #c42b1c; }
QPushButton[role="captionClose"]:pressed { background: #a3261a; }

QPushButton[role="chip"] {
    background: @sunken; border: 1px solid @lineSoft; border-radius: 8px;
    padding: 8px 10px; color: @textSecondary; font-size: 12px; text-align: left;
}
QPushButton[role="chip"]:hover { background: @surface; border-color: @accent; color: @text; }

/* Segmented switch between sibling pages. */
QFrame[role="segmented"] { background: @sunken; border: 1px solid @line; border-radius: 8px; }
QPushButton[role="segment"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px;
    padding: 5px 14px; color: @textSecondary; font-size: 12px; font-weight: 600;
}
QPushButton[role="segment"]:hover { color: @text; background: @surface; }
QPushButton[role="segmentActive"] {
    background: @surfaceRaised; border: 1px solid @line; border-radius: 8px;
    padding: 5px 14px; color: @text; font-size: 12px; font-weight: 600;
}

/* A whole list row that acts as a button (event rows in the review rail). */
QPushButton[role="row"] {
    background: transparent; border: none; border-radius: 8px; padding: 0; text-align: left;
}
QPushButton[role="row"]:hover { background: @surfaceRaised; }
QPushButton[role="row"]:pressed { background: @surface; }

QPushButton[role="icon"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px;
    padding: 5px; color: @textSecondary; min-width: 28px;
}
QPushButton[role="icon"]:hover { background: @surfaceRaised; border-color: @line; color: @text; }

QPushButton[role="overlay"] {
    background: @plate; border: 1px solid transparent; border-radius: 8px;
    padding: 5px 10px; color: @onAccent; font-size: 12px;
}
QPushButton[role="overlay"]:hover { color: @onAccent; border-color: @accent; }
QPushButton[role="overlayActive"] {
    background: @accent; border: 1px solid @accent; border-radius: 8px;
    padding: 5px 10px; color: @onAccent; font-size: 12px; font-weight: 600;
}

/* ---- Inputs ---------------------------------------------------------- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateEdit {
    background: @sunken; border: 1px solid @line; border-radius: 8px;
    padding: 7px 10px; color: @text; selection-background-color: @accent;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover, QDateEdit:hover { border-color: @lineStrong; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QDateEdit:focus { border-color: @accent; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled {
    color: @disabled; background: @sunken; border-color: @lineSoft;
}
QComboBox::drop-down, QDateEdit::drop-down { border: none; width: 26px; }
QComboBox::down-arrow, QDateEdit::down-arrow { image: url(:/aquatrack/caret-down.svg); width: 12px; height: 12px; }
QAbstractSpinBox { padding-right: 26px; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button {
    subcontrol-origin: border; width: 24px; border: none; background: transparent;
}
QAbstractSpinBox::up-button { subcontrol-position: top right; margin: 2px 2px 0px 0px; border-top-right-radius: 8px; }
QAbstractSpinBox::down-button { subcontrol-position: bottom right; margin: 0px 2px 2px 0px; border-bottom-right-radius: 8px; }
QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover { background: @surfaceHover; }
QAbstractSpinBox::up-arrow { image: url(:/aquatrack/caret-up.svg); width: 10px; height: 10px; }
QAbstractSpinBox::down-arrow { image: url(:/aquatrack/caret-down.svg); width: 10px; height: 10px; }
QComboBox QAbstractItemView {
    background: @surfaceRaised; border: 1px solid @line; border-radius: 8px;
    selection-background-color: @accentTint; selection-color: @text; outline: 0;
}

QCheckBox { background: transparent; color: @textSecondary; spacing: 8px; }
QCheckBox::indicator {
    width: 15px; height: 15px; border: 1px solid @line; border-radius: 4px; background: @sunken;
}
QCheckBox::indicator:hover { border-color: @accentHover; }
QCheckBox::indicator:checked {
    background: @accent; border-color: @accent; image: url(:/aquatrack/check.svg);
}

/* ---- Review log -------------------------------------------------------- */
QPlainTextEdit#activityLog {
    background: @sunken; border: 1px solid @lineSoft; border-radius: 8px;
    font-family: "Cascadia Mono", "Consolas", monospace; font-size: 12px;
    color: @textSecondary; padding: 6px 8px;
    selection-background-color: @accentSunken; selection-color: @text;
}

/* ---- Report builder ----------------------------------------------------- */
#reportDialog { background: @canvas; }
#reportRail { background: @chrome; border: none; border-right: 1px solid @line; }
#reportBar { background: @chrome; border: none; border-bottom: 1px solid @line; }
#reportFooter { background: @chrome; border: none; border-top: 1px solid @line; }
QListWidget[role="ticks"] {
    background: @sunken; border: 1px solid @line; border-radius: 8px; outline: none; padding: 3px;
}
QListWidget[role="ticks"]::item {
    border: none; border-radius: 6px; padding: 0 6px; min-height: 30px; color: @text;
}
QListWidget[role="ticks"]::item:hover { background: @surface; }
QListWidget[role="ticks"]::item:selected { background: @surfaceRaised; color: @text; }
QListWidget[role="ticks"]::indicator {
    width: 15px; height: 15px; border: 1px solid @lineStrong; border-radius: 4px; background: @sunken;
    margin-right: 6px;
}
QListWidget[role="ticks"]::indicator:checked {
    background: @accent; border-color: @accent; image: url(:/aquatrack/check.svg);
}

/* ---- Settings window --------------------------------------------------- */
#settingsWindow { background: @canvas; }
#settingsRail { background: @chrome; border: none; border-right: 1px solid @line; }
#settingsFooter { background: @chrome; border: none; border-top: 1px solid @line; }
QListWidget#settingsCategories { background: transparent; border: none; outline: none; }
QListWidget#settingsCategories::item {
    border: none; border-radius: 8px; padding: 0 10px; margin: 1px 0; color: @textSecondary;
}
QListWidget#settingsCategories::item:hover:!selected { background: @surface; color: @text; }
QListWidget#settingsCategories::item:selected { background: @surfaceRaised; color: @text; }

/* ---- Review transport ------------------------------------------------ */
#transportBar { background: @chrome; border-top: 1px solid @line; }
QPushButton[role="transport"] {
    background: transparent; border: none; border-radius: 15px; padding: 0;
    min-width: 30px; max-width: 30px; min-height: 30px; max-height: 30px;
}
QPushButton[role="transport"]:hover   { background: @surfaceRaised; }
QPushButton[role="transport"]:pressed { background: @surface; }
QPushButton[role="play"] {
    background: @surfaceHover; border: none; border-radius: 17px;
    min-width: 34px; max-width: 34px; min-height: 34px; max-height: 34px; padding: 0;
}
QPushButton[role="play"]:hover    { background: @lineStrong; }
QPushButton[role="play"]:pressed  { background: @surfaceRaised; }
QPushButton[role="play"]:disabled { background: @surfaceRaised; }
QLabel[role="clock"] { font-size: 13px; font-weight: 600; color: @text; }
QLabel[role="clock"]:disabled { color: @textDim; }
QLabel[role="clockTotal"] { font-size: 12px; color: @textDim; }
QPushButton#playbackResolution { padding: 4px 24px 4px 9px; }
QPushButton#playbackResolution::menu-indicator {
    image: url(:/aquatrack/caret-down.svg); width: 12px; height: 12px;
    subcontrol-origin: border; subcontrol-position: right center; right: 7px;
}
#frameScrubber::handle:horizontal {
    width: 12px; height: 12px; margin: -4px 0; border-radius: 6px;
    background: @accentHover; border: none;
}
#frameScrubber::handle:horizontal:hover { background: @text; }
#frameScrubber::handle:horizontal:disabled { background: @lineStrong; }
#frameScrubber::sub-page:horizontal:disabled { background: @line; }

/* ---- Sliders --------------------------------------------------------- */
QSlider { background: transparent; }
QSlider::groove:horizontal { height: 4px; background: @line; border-radius: 2px; }
QSlider::sub-page:horizontal {
    background: @accent;
    border-radius: 2px;
}
QSlider::add-page:horizontal { background: @line; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 12px; height: 12px; margin: -6px 0; border-radius: 7px;
    background: @onAccent; border: 2px solid @accent;
}
QSlider::handle:horizontal:hover { border-color: @accentHover; }

)SHEET")
    // More literals: MSVC caps one string literal at 16 KB.
    + QStringLiteral(R"SHEET(
/* ---- Lists and tables ------------------------------------------------ */
QListWidget, QTreeWidget, QTableView {
    background: @sunken; border: 1px solid @lineSoft; border-radius: 8px;
    outline: 0; alternate-background-color: @surface;
}
/* No colour on ::item: it would override per-item foregrounds (track
   colours, dimmed missing entries). The list's own colour is the default. */
QListWidget { color: @textSecondary; }
QListWidget::item { border-bottom: 1px solid @lineSoft; padding: 8px; }
QListWidget::item:selected { background: @accentTint; color: @text; }
QListWidget::item:hover { background: @surface; }
QListWidget#mediaGrid::item { border: 1px solid transparent; border-radius: 8px; padding: 6px; }
QListWidget#mediaGrid::item:selected { background: @accentTint; border-color: @accent; }
QHeaderView::section {
    background: @surface; color: @textDim; border: none;
    border-bottom: 1px solid @line; padding: 7px 11px;
    font-size: 11px; font-weight: 700; letter-spacing: 0.3px;
}
QTableView { gridline-color: @lineSoft; }
QTableView::item { padding: 6px 8px; border: none; }
QTableView::item:selected { background: @accentTint; color: @text; }

/* ---- Tabs ------------------------------------------------------------ */
QTabWidget::pane { background: transparent; border: none; border-top: 1px solid @lineSoft; }
QTabBar::tab {
    background: transparent; color: @textDim; padding: 8px 14px;
    border-bottom: 2px solid transparent; font-size: 12px; font-weight: 600;
}
QTabBar::tab:hover { color: @textSecondary; }
QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; }
/* No baseline under the tabs: the style draws it light, a stray white rule. */
QTabBar { qproperty-drawBase: 0; background: transparent; }
/* Small word buttons that sit in a strip (Copy, Clear). */
QPushButton[role="ghost"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px;
    padding: 3px 9px; color: @textDim; font-size: 12px;
}
QPushButton[role="ghost"]:hover { color: @text; background: @surface; border-color: @lineSoft; }
QPushButton[role="ghost"]:pressed { background: @surfaceRaised; }

/* ---- Scrollbars ------------------------------------------------------ */
/* The strip a scroll bar sits in; canvas-coloured otherwise. */
QWidget#qt_scrollarea_vcontainer, QWidget#qt_scrollarea_hcontainer { background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: @line; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: @lineStrong; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: @line; border-radius: 4px; min-width: 30px; }
QScrollBar::handle:horizontal:hover { background: @lineStrong; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QScrollArea { border: none; background: transparent; }
/* What scrolls shows the surface it sits on, not a canvas-coloured block. */
QScrollArea > QWidget, QScrollArea > QWidget > QWidget { background: transparent; }

/* ---- Menus ----------------------------------------------------------- */
QMenu {
    background: @surfaceRaised; border: 1px solid @line; border-radius: 8px; padding: 5px;
}
QMenu::item { padding: 7px 24px 7px 10px; border-radius: 8px; color: @text; }
QMenu::item:selected { background: @accentTint; }
QMenu::item:disabled { color: @disabled; }
QMenu::icon { padding-left: 10px; }
QMenu::separator { height: 1px; background: @line; margin: 5px 8px; }

/* ---- Dialogs --------------------------------------------------------- */
QMessageBox, QInputDialog, QFileDialog { background: @surface; }
QInputDialog QPlainTextEdit, QPlainTextEdit#reportIntroduction {
    background: @sunken; border: 1px solid @line; border-radius: 8px;
    padding: 6px; color: @text; selection-background-color: @accent;
}
QInputDialog QPlainTextEdit:focus, QPlainTextEdit#reportIntroduction:focus { border-color: @accent; }

/* ---- Status bar ------------------------------------------------------ */
QStatusBar { background: @chrome; color: @textDim; border-top: 1px solid @lineSoft; }
QStatusBar::item { border: none; }
)SHEET")
    + QStringLiteral(R"SHEET(
/* ---- App menu (File, Edit, ...) in the title bar --------------------- */
QMenuBar { background: transparent; color: @textSecondary; font-size: 13px; }
QMenuBar::item { background: transparent; padding: 5px 10px; border-radius: 8px; }
QMenuBar::item:selected, QMenuBar::item:pressed { background: @surfaceHover; color: @text; }

/* ---- Command bar: the page's tools under the title bar --------------- */
QWidget#commandBar { background: @chrome; border-bottom: 1px solid @lineSoft; }
QToolButton[role="command"] {
    background: transparent; border: 1px solid transparent; border-radius: 8px;
    padding: 0px;
}
QToolButton[role="command"]:hover { background: @surfaceHover; border-color: @lineSoft; color: @text; }
QToolButton[role="command"]:pressed { background: @surfaceRaised; }
/* The active tool (Select / Draw box). */
QToolButton[role="command"]:checked { background: @accentTint; border-color: @accent; color: @text; }
QToolButton[role="command"]:disabled { color: @disabled; }
/* The usual next step on the page. */
QToolButton[role="commandPrimary"] {
    background: @accent; border: 1px solid @accent; border-radius: 8px;
    padding: 0px;
}
QToolButton[role="commandPrimary"]:hover { background: @accentSunken; border-color: @accentSunken; }
QToolButton[role="commandPrimary"]:pressed { background: @accentSunken; }
QToolButton[role="commandPrimary"]:disabled {
    background: transparent; border-color: transparent; color: @disabled;
}
QFrame[role="commandSeparator"] { background: @line; min-width: 1px; max-width: 1px; margin: 0px 8px; }
)SHEET"));
}

}  // namespace aquatrack::ui
