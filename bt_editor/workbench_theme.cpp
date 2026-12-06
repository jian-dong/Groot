#include "workbench_theme.h"

#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QSignalBlocker>
#include <QStringList>

#include <array>

namespace WorkbenchTheme
{
namespace
{
constexpr int CustomPreset = 4;
constexpr auto PresetKey = "Appearance/preset";
constexpr auto ColorsKey = "Appearance/customColors";

const std::array<Colors, CustomPreset> Presets{{
    {"#f1f3f6", "#ffffff", "#192536", "#2769ad", "#2b2b2b", "#505050", "#27858a"},
    {"#f1f3f6", "#ffffff", "#192536", "#2769ad", "#e7edf4", "#465369", "#216e77"},
    {"#272d37", "#333b48", "#f0f3f8", "#619ccc", "#202634", "#465369", "#6cc2bd"},
    {"#151922", "#202530", "#edf1f8", "#6b9dc9", "#10141c", "#343d50", "#48bdb0"},
}};

struct ColorField
{
    QColor Colors::*member;
    const char* label;
    QLineEdit* input = nullptr;
    QLabel* swatch = nullptr;
};

auto fields()
{
    return std::array<ColorField, 7>{{
        {&Colors::window, QT_TRANSLATE_NOOP("WorkbenchTheme", "Window background")},
        {&Colors::panel, QT_TRANSLATE_NOOP("WorkbenchTheme", "Fields and panels")},
        {&Colors::text, QT_TRANSLATE_NOOP("WorkbenchTheme", "Text")},
        {&Colors::accent, QT_TRANSLATE_NOOP("WorkbenchTheme", "Selection")},
        {&Colors::canvas, QT_TRANSLATE_NOOP("WorkbenchTheme", "Tree canvas")},
        {&Colors::node, QT_TRANSLATE_NOOP("WorkbenchTheme", "Node fill")},
        {&Colors::connection, QT_TRANSLATE_NOOP("WorkbenchTheme", "Tree connections")},
    }};
}

int presetFromSettings(const QSettings& settings)
{
    const auto value = settings.value(PresetKey, 0).toInt();
    return value >= 0 && value <= CustomPreset ? value : 0;
}

Colors customFromSettings(const QSettings& settings)
{
    Colors custom = Presets[0];
    const auto stored = settings.value(ColorsKey).toStringList();
    const auto colorFields = fields();
    for (qsizetype i = 0; i < stored.size() && i < static_cast<qsizetype>(colorFields.size()); ++i)
    {
        const QColor color(stored[i]);
        if (color.isValid())
        {
            custom.*colorFields[i].member = color;
        }
    }
    return custom;
}

QString translate(const char* label)
{
    return QCoreApplication::translate("WorkbenchTheme", label);
}
}  // namespace

Colors savedColors()
{
    const QSettings settings;
    const auto preset = presetFromSettings(settings);
    return preset == CustomPreset ? customFromSettings(settings) : Presets[preset];
}

void applyPalette(const Colors& colors)
{
    QPalette palette;
    palette.setColor(QPalette::Window, colors.window);
    palette.setColor(QPalette::Base, colors.panel);
    palette.setColor(QPalette::AlternateBase, colors.window);
    palette.setColor(QPalette::Button, colors.panel);
    palette.setColor(QPalette::ToolTipBase, colors.panel);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText})
    {
        palette.setColor(role, colors.text);
        palette.setColor(QPalette::Disabled, role, QColor::fromRgbF(
            (colors.text.redF() + colors.window.redF()) / 2,
            (colors.text.greenF() + colors.window.greenF()) / 2,
            (colors.text.blueF() + colors.window.blueF()) / 2));
    }
    palette.setColor(QPalette::Highlight, colors.accent);
    palette.setColor(QPalette::HighlightedText, colors.accent.lightnessF() > 0.6 ? Qt::black : Qt::white);
    palette.setColor(QPalette::Link, colors.accent);
    QApplication::setPalette(palette);
}

void edit(QWidget* parent, const std::function<void(const Colors&)>& preview)
{
    QSettings settings;
    const auto initial = savedColors();
    Colors custom = customFromSettings(settings);

    QDialog dialog(parent);
    dialog.setObjectName("themeDialog");
    dialog.setWindowTitle(translate("Theme Preferences"));
    auto* layout = new QFormLayout(&dialog);
    auto* preset = new QComboBox(&dialog);
    preset->setObjectName("themePreset");
    preset->addItems({translate("Classic"), translate("Light"), translate("Dark"),
                     translate("Darker"), translate("Custom")});
    preset->setCurrentIndex(presetFromSettings(settings));
    layout->addRow(translate("Theme"), preset);

    auto colorFields = fields();
    auto* hexColor = new QRegularExpressionValidator(QRegularExpression("#[0-9a-fA-F]{6}"), &dialog);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto showColors = [&](const Colors& colors) {
        for (const auto& field : colorFields)
        {
            const auto code = (colors.*field.member).name();
            const QSignalBlocker block(field.input);
            field.input->setText(code);
            field.swatch->setStyleSheet(QStringLiteral("background: %1; border: 1px solid palette(mid);").arg(code));
        }
        buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
        preview(colors);
    };

    auto applyCustom = [&] {
        auto candidate = custom;
        for (const auto& field : colorFields)
        {
            if (!field.input->hasAcceptableInput())
            {
                buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
                return;
            }
            candidate.*field.member = QColor(field.input->text());
            field.swatch->setStyleSheet(QStringLiteral("background: %1; border: 1px solid palette(mid);")
                                            .arg(field.input->text()));
        }
        const QSignalBlocker block(preset);
        preset->setCurrentIndex(CustomPreset);
        custom = candidate;
        buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
        preview(custom);
    };

    for (auto& field : colorFields)
    {
        auto* row = new QWidget(&dialog);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        field.swatch = new QLabel(row);
        field.swatch->setFixedSize(24, 22);
        field.input = new QLineEdit(row);
        field.input->setObjectName(QStringLiteral("themeColor%1").arg(&field - colorFields.data()));
        field.input->setValidator(hexColor);
        field.input->setMaxLength(7);
        field.input->setAccessibleName(translate(field.label));
        auto* choose = new QPushButton(translate("Choose…"), row);
        rowLayout->addWidget(field.swatch);
        rowLayout->addWidget(field.input);
        rowLayout->addWidget(choose);
        layout->addRow(translate(field.label), row);
        QObject::connect(field.input, &QLineEdit::textEdited, &dialog, applyCustom);
        QObject::connect(choose, &QPushButton::clicked, &dialog, [&, input = field.input, label = field.label] {
            const auto color = QColorDialog::getColor(QColor(input->text()), &dialog, translate(label));
            if (color.isValid())
            {
                input->setText(color.name());
                applyCustom();
            }
        });
    }
    layout->addRow(buttons);
    QObject::connect(preset, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        showColors(index == CustomPreset ? custom : Presets[index]);
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    showColors(initial);

    if (dialog.exec() == QDialog::Accepted)
    {
        settings.setValue(PresetKey, preset->currentIndex());
        QStringList stored;
        for (const auto& field : colorFields)
        {
            stored.append((custom.*field.member).name());
        }
        settings.setValue(ColorsKey, stored);
    }
    else
    {
        preview(initial);
    }
}
}  // namespace WorkbenchTheme
