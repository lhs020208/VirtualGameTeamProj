#include "ProcessComboBox.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"

UProcessComboBox::UProcessComboBox(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    const FLinearColor Ink = FColor(24, 49, 64);
    const FLinearColor Border = FColor(117, 144, 157);
    const FSlateColorBrush Normal(FLinearColor::White);
    const FSlateColorBrush Hover(FLinearColor(FColor(230, 243, 249)));
    const FSlateColorBrush Selected(FLinearColor(FColor(183, 221, 238)));
    const FSlateColorBrush SelectedHover(FLinearColor(FColor(162, 207, 228)));

    auto Rows = GetItemStyle();
    Rows.SetEvenRowBackgroundBrush(Normal).SetOddRowBackgroundBrush(Normal);
    Rows.SetEvenRowBackgroundHoveredBrush(Hover).SetOddRowBackgroundHoveredBrush(Hover);
    Rows.SetActiveBrush(Selected).SetInactiveBrush(Selected);
    Rows.SetActiveHoveredBrush(SelectedHover).SetInactiveHoveredBrush(SelectedHover);
    Rows.SetTextColor(Ink).SetSelectedTextColor(Ink);
    SetItemStyle(Rows);

    auto Style = GetWidgetStyle();
    auto& Combo = Style.ComboButtonStyle;
    Combo.SetMenuBorderBrush(FSlateRoundedBoxBrush(FLinearColor::White, 3.f, Border, 1.f));
    Combo.SetMenuBorderPadding(FMargin(2.f));
    auto& Button = Combo.ButtonStyle;
    Button.SetNormal(FSlateRoundedBoxBrush(FLinearColor::White, 4.f, Border, 1.f));
    Button.SetHovered(Hover).SetPressed(Selected).SetDisabled(FSlateColorBrush(FLinearColor(FColor(232, 238, 241))));
    Button.SetNormalForeground(Ink).SetHoveredForeground(Ink).SetPressedForeground(Ink);
    Button.SetDisabledForeground(FLinearColor(FColor(75, 92, 102)));
    Combo.DownArrowImage.TintColor = Ink;
    SetWidgetStyle(Style);
    InitForegroundColor(Ink);
}
