// Opt-in editor integration probe. Route the click through Slate's painted hit-test grid.
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "ProcessUIStateAdapter.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "Input/Events.h"
#include "Layout/WidgetPath.h"
#include "Misc/CommandLine.h"
#include "Widgets/SWindow.h"

namespace
{
void ClickChargeLeft(UWorld* World)
{
 if (!World || World->WorldType != EWorldType::PIE || !FParse::Param(FCommandLine::Get(), TEXT("VerifyChargeClick"))) return;
 const auto* UI = World->GetSubsystem<UProcessUIStateSubsystem>();
 auto* Button = UI && UI->StatusWidget ? Cast<UButton>(UI->StatusWidget->GetWidgetFromName(TEXT("ParticleApply"))) : nullptr;
 if (!Button || !Button->GetIsEnabled() || !Button->GetCachedWidget().IsValid()) return;
 auto& Slate = FSlateApplication::Get();
 const auto Widget = Button->GetCachedWidget().ToSharedRef();
 const auto Window = Slate.FindWidgetWindow(Widget);
 if (!Window.IsValid()) return;
 const auto& Geometry = Widget->GetTickSpaceGeometry();
 const FVector2D Point = Geometry.LocalToAbsolute(FVector2D(3., Geometry.GetLocalSize().Y / 2.));
 const FWidgetPath Hit = Slate.LocateWindowUnderMouse(Point, {Window.ToSharedRef()}, true);
 const bool OnButton = Hit.IsValid() && Hit.ContainsWidget(&Widget.Get());
 UE_LOG(LogTemp, Display, TEXT("CHARGE_LEFT_HIT point=%s size=%s hits_apply=%d"), *Point.ToString(), *Geometry.GetLocalSize().ToString(), OnButton);
 if (!OnButton) return;
 const TSet<FKey> DownKeys{EKeys::LeftMouseButton}, UpKeys;
 Slate.RoutePointerMoveEvent(Hit, FPointerEvent(0, Point, Point, UpKeys, EKeys::Invalid, 0, FModifierKeysState()), false);
 Slate.RoutePointerDownEvent(Hit, FPointerEvent(0, Point, Point, DownKeys, EKeys::LeftMouseButton, 0, FModifierKeysState()));
 Slate.RoutePointerUpEvent(Hit, FPointerEvent(0, Point, Point, UpKeys, EKeys::LeftMouseButton, 0, FModifierKeysState()));
}
FAutoConsoleCommandWithWorld ClickCommand(TEXT("PlantUI.TestChargeLeftClick"), TEXT("Opt-in PIE charge button hit test (resets the test charge)."), FConsoleCommandWithWorldDelegate::CreateStatic(&ClickChargeLeft));
}
#endif
