#include "ProcessControlUI.h"
#include "ProcessControlService.h"
#include "ProcessNumericField.h"
#include "ProcessDisplay.h"
#include "PowderPlantTest.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Components/EditableTextBox.h"
#include "Brushes/SlateRoundedBoxBrush.h"

namespace {
bool DraftCount(const FString& Text,int32& Count)
{
 const FString Digits=Text.TrimStartAndEnd();
 if(Digits.IsEmpty())return false;
 int32 Value=0;
 for(TCHAR C:Digits){
  if(C<'0'||C>'9')return false;
  Value=Value*10+(C-'0');if(Value>100000)return false;
 }
 Count=Value;return true;
}
}
void UProcessControlUI::BuildParticleControls(UCanvasPanel* Root){
 auto* W=Widget.Get();auto* Tree=W->WidgetTree.Get();
 auto Text=[&](const FString& V,const TCHAR* N=TEXT("")){auto* T=Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(),N);auto F=T->GetFont();F.Size=22;T->SetFont(F);T->SetColorAndOpacity(FLinearColor(.035f,.075f,.12f));T->SetText(FText::FromString(V));T->SetAutoWrapText(true);return T;};
 ParticleSettingsPanel=Tree->ConstructWidget<UBorder>(UBorder::StaticClass(),TEXT("ParticleSettingsPanel"));ParticleSettingsPanel->SetPadding(FMargin(20));ParticleSettingsPanel->SetBrushColor(FLinearColor(.95f,.97f,.985f));
 auto* Slot=Root->AddChildToCanvas(ParticleSettingsPanel);Slot->SetAnchors(FAnchors(0,0,1,1));Slot->SetOffsets(FMargin(20,230,20,166));Slot->SetZOrder(60);
 auto* Scroll=Tree->ConstructWidget<UScrollBox>();ParticleSettingsPanel->SetContent(Scroll);auto* Box=Tree->ConstructWidget<UVerticalBox>();Scroll->AddChild(Box);
 Box->AddChildToVerticalBox(Text(TEXT("시뮬레이션 방식 · 시작 전에 선택")));
 auto* Modes=Tree->ConstructWidget<UHorizontalBox>();Box->AddChildToVerticalBox(Modes)->SetPadding(FMargin(0,8));
 auto ModeButton=[&](const TCHAR* N,const TCHAR* Caption){auto* B=Tree->ConstructWidget<UButton>(UButton::StaticClass(),N);ProcessDisplay::MouseOnly(B);B->AddChild(Text(Caption));auto* S=Modes->AddChildToHorizontalBox(B);S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));S->SetPadding(FMargin(0,0,8,0));return B;};
 ModeButton(TEXT("ParticleModeFormal"),TEXT("정식 시뮬레이션 · OpenCL"))->OnClicked.AddDynamic(this,&UProcessControlUI::SelectFormalSimulation);
 ModeButton(TEXT("ParticleModeSimplified"),TEXT("간이 시뮬레이션"))->OnClicked.AddDynamic(this,&UProcessControlUI::SelectSimplifiedSimulation);
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ParticleModeStatus")))->SetPadding(FMargin(0,4));
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ParticleModeDescription")))->SetPadding(FMargin(0,4,0,12));
 Box->AddChildToVerticalBox(Text(TEXT("① 원료 준비 · 호퍼별 처음 담을 개수와 입자 지름")));
 Box->AddChildToVerticalBox(Text(TEXT("공급호퍼별 개수입니다. 아래 적용 버튼을 누르면 선택한 방식으로 입자 위치·시간·밸브·혼합기 상태를 초기화합니다. 레시피는 유지됩니다. 전체 0개이면 어느 방식을 선택해도 입자 계산 없이 설비만 1배속·60fps로 실행합니다.")))->SetPadding(FMargin(0,8,0,16));
 auto* S=Service.Get();const int32 Count=S&&S->State.Snapshot.InitialSupplierCounts.Num()==3?3:6;
 for(int32 I=0;I<Count;++I){auto* Row=Tree->ConstructWidget<UHorizontalBox>();Box->AddChildToVerticalBox(Row)->SetPadding(FMargin(0,6));Row->AddChildToHorizontalBox(Text(FString::Printf(TEXT("공급 %c  "),'A'+I)))->SetVerticalAlignment(VAlign_Center);
  FString N=FString::Printf(TEXT("ParticleCount%d"),I);auto* Input=Tree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),FName(*N));Row->AddChildToHorizontalBox(Input)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
  auto* Field=NewObject<UProcessNumericField>(this);Field->Attach(W,*N,TEXT("개"),100,0,100000);ParticleCountFields.Add(Field);
  const FString D=FString::Printf(TEXT("ParticleDiameter%d"),I);
  Row->AddChildToHorizontalBox(Text(TEXT(" 지름 ")));
  auto* Diameter=Tree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),FName(*D));
  Row->AddChildToHorizontalBox(Diameter)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
  auto* Size=NewObject<UProcessNumericField>(this);Size->Attach(W,*D,TEXT("mm"),.1,2,20);ParticleDiameterFields.Add(Size);
  Box->AddChildToVerticalBox(Text(TEXT(""),*FString::Printf(TEXT("ChargeComparison%d"),I)));
 }
 auto Button=[&](const TCHAR* N,const TCHAR* Caption){auto* B=Tree->ConstructWidget<UButton>(UButton::StaticClass(),N);ProcessDisplay::MouseOnly(B);B->AddChild(Text(Caption));auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(FLinearColor(.83f,.90f,.95f),6.f);Style.Hovered=FSlateRoundedBoxBrush(FLinearColor(.70f,.83f,.92f),6.f);Style.Pressed=FSlateRoundedBoxBrush(FLinearColor(.58f,.75f,.87f),6.f);Style.NormalPadding=Style.PressedPadding=FMargin(12,10);B->SetStyle(Style);Box->AddChildToVerticalBox(B)->SetPadding(FMargin(0,8));return B;};
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ChargeCommonDiameter")));
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ChargeTotal")));
 Button(TEXT("ParticleClearDraft"),TEXT("전체 0개 입력 · 설비만 시험"))->OnClicked.AddDynamic(this,&UProcessControlUI::ClearParticleDraft);
 Button(TEXT("ParticleApply"),TEXT("시뮬레이션 방식·입자 수 적용하고 초기화"))->OnClicked.AddDynamic(this,&UProcessControlUI::ApplyParticleSettings);
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ParticleSettingsMessage")));
 Box->AddChildToVerticalBox(Text(TEXT("WH-101 사전 계량 확인 (선택) · 가상 기준 하중 100 g")));
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ScaleStatus")));
 Button(TEXT("ScaleAdvance"),TEXT("빈 호퍼 0 g 확인"))->OnClicked.AddDynamic(this,&UProcessControlUI::AdvanceScaleCheck);
 Button(TEXT("ScaleCancel"),TEXT("계량 확인 취소"))->OnClicked.AddDynamic(this,&UProcessControlUI::CancelScaleCheck);
 Button(TEXT("ParticleSettingsClose"),TEXT("공정 화면으로 돌아가기"))->OnClicked.AddDynamic(this,&UProcessControlUI::ToggleParticleSettings);
 ParticleSettingsPanel->SetVisibility(ESlateVisibility::Collapsed);
}
void UProcessControlUI::ToggleParticleSettings(){
 ParticleSettingsOpen=!ParticleSettingsOpen;
 if(ParticleSettingsOpen){RecipeOpen=false;OperatorDetailsOpen=false;auto* S=Service.Get();auto Counts=S?S->State.Snapshot.InitialSupplierCounts:TArray<int32>();
  auto* A=S?S->GetSource():nullptr;
  ParticleModeDraft=A?A->SimulationMode:EPlantSimulationMode::Formal;
  for(int I=0;I<ParticleCountFields.Num();++I){ParticleCountFields[I]->Input->SetText(FText::FromString(Counts.IsValidIndex(I)?FString::FromInt(Counts[I]):FString()));ParticleCountFields[I]->Touched=false;}
  const auto Sizes=S?S->LoadedDiametersMm():TArray<double>();
  for(int I=0;I<ParticleDiameterFields.Num();++I){auto* F=ParticleDiameterFields[I].Get();
   F->Input->SetText(FText::FromString(Sizes.IsValidIndex(I)?ProcessDisplay::Exact(Sizes[I]):FString()));F->Touched=false;
  }
  ParticleSettingsMessage=TEXT("설정은 이 PC에 저장되어 같은 설비의 다음 실행에도 적용됩니다.");
 }Refresh();
}
void UProcessControlUI::SelectFormalSimulation(){ParticleModeDraft=EPlantSimulationMode::Formal;ParticleSettingsMessage=TEXT("정식 시뮬레이션을 선택했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::SelectSimplifiedSimulation(){ParticleModeDraft=EPlantSimulationMode::Simplified;ParticleSettingsMessage=TEXT("간이 시뮬레이션을 선택했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::ClearParticleDraft(){for(auto F:ParticleCountFields)F->Input->SetText(FText::FromString(TEXT("0")));ParticleSettingsMessage=TEXT("0개를 입력했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::ApplyParticleSettings(){
 TArray<int32> Counts;
 for(auto F:ParticleCountFields){int32 V=0;if(!DraftCount(F->Input->GetText().ToString(),V)){ParticleSettingsMessage=TEXT("호퍼별로 0~100000 사이의 정수를 입력하세요.");Refresh();return;}Counts.Add(V);}
 TArray<double> Diameters;
 for(const auto& F:ParticleDiameterFields){
  double Mm=0;
  if(!ProcessDisplay::Parse(F->Input->GetText().ToString(),Mm)||!ProcessRecipe::ValidDiameter(Mm)){ParticleSettingsMessage=TEXT("입자 지름은 2 mm 이상 20 mm 미만입니다.");Refresh();return;}
  Diameters.Add(Mm);
 }
 if(auto* S=Service.Get())S->ApplyParticleSettings(Counts,ParticleModeDraft,ParticleSettingsMessage,Diameters);else ParticleSettingsMessage=TEXT("연결된 설비가 없습니다.");Refresh();
}
void UProcessControlUI::RefreshParticleControls(){
 if(!ParticleSettingsPanel)return;
 if(RecipeOpen||OperatorDetailsOpen)ParticleSettingsOpen=false;
 ParticleSettingsPanel->SetVisibility(ParticleSettingsOpen?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
 if(!ParticleSettingsOpen)return;
 auto* S=Service.Get();auto* W=Widget.Get();if(!S||!W)return;
 auto* A=S->GetSource();
  auto ModeName=[](EPlantSimulationMode Mode){return Mode==EPlantSimulationMode::Formal?TEXT("정식 · OpenCL"):TEXT("간이");};
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("ParticleModeStatus"))))T->SetText(FText::FromString(FString::Printf(TEXT("선택: %s  |  현재 적용: %s%s"),ModeName(ParticleModeDraft),A?ModeName(A->SimulationMode):TEXT("연결 없음"),A&&A->ParticleCount==0?TEXT(" · 0개 / 설비만 실행"):TEXT(""))));
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("ParticleModeDescription"))))T->SetText(FText::FromString(ParticleModeDraft==EPlantSimulationMode::Formal?TEXT("현재 사용 중인 OpenCL 입자 시뮬레이션입니다."):TEXT("모든 입자를 개별 계산합니다. GPU를 다른 작업과 공유하며 계산이 끝나는 대로 시뮬레이션을 진행합니다.")));
  for(const TCHAR* Name:{TEXT("ParticleModeFormal"),TEXT("ParticleModeSimplified")})if(auto* B=Cast<UButton>(W->GetWidgetFromName(Name))){const bool Selected=(FString(Name)==TEXT("ParticleModeFormal"))==(ParticleModeDraft==EPlantSimulationMode::Formal);auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(Selected?FLinearColor(.42f,.76f,.91f):FLinearColor(.83f,.90f,.95f),6.f);Style.Hovered=FSlateRoundedBoxBrush(FLinearColor(.65f,.82f,.93f),6.f);Style.Pressed=FSlateRoundedBoxBrush(FLinearColor(.42f,.70f,.85f),6.f);Style.NormalPadding=Style.PressedPadding=FMargin(12,12);B->SetStyle(Style);B->SetIsEnabled(A&&!S->WebOwnsControl());}
 const double Now=FPlatformTime::Seconds();
 const auto& Counts=S->State.Snapshot.InitialSupplierCounts;
 auto Label=[&](const FString& Name,const FString& Value){
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(FName(*Name))))T->SetText(FText::FromString(Value));
 };
 const auto Sizes=S->LoadedDiametersMm();
 int32 Sum=0,AppliedSum=0;bool Valid=true;
 for(int32 I=0;I<ParticleCountFields.Num();++I){
  auto* F=ParticleCountFields[I].Get();int32 V=0;
  const bool Integer=DraftCount(F->Input->GetText().ToString(),V);
  if(Integer)Sum+=V;else Valid=false;
  if(Counts.IsValidIndex(I))AppliedSum+=Counts[I];
  F->Refresh(Counts.IsValidIndex(I)?Counts[I]:0,Counts.IsValidIndex(I),Integer?FString():TEXT("0~100,000개 정수를 입력하세요."));
  auto* Size=ParticleDiameterFields[I].Get(); double Mm=0;
  const bool Good=ProcessDisplay::Parse(Size->Input->GetText().ToString(),Mm)&&ProcessRecipe::ValidDiameter(Mm);
  if(!Good)Valid=false;
  Size->Refresh(Sizes.IsValidIndex(I)?Sizes[I]:0,Sizes.IsValidIndex(I),Good?FString():TEXT("2 mm 이상 20 mm 미만"));
  Label(FString::Printf(TEXT("ChargeComparison%d"),I),S->ChargeComparison(I,Now));
 }
 {
  auto* A=S->GetSource();
  auto ModeName=[](EPlantSimulationMode Mode){return Mode==EPlantSimulationMode::Formal?TEXT("정식 · OpenCL"):TEXT("간이");};
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("ParticleModeStatus"))))T->SetText(FText::FromString(FString::Printf(TEXT("선택: %s  |  현재 적용: %s%s"),ModeName(ParticleModeDraft),A?ModeName(A->SimulationMode):TEXT("연결 없음"),A&&A->ParticleCount==0?TEXT(" · 0개 / 설비만 실행"):TEXT(""))));
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("ParticleModeDescription"))))T->SetText(FText::FromString(ParticleModeDraft==EPlantSimulationMode::Formal?TEXT("현재 사용 중인 OpenCL 입자 시뮬레이션입니다."):TEXT("모든 입자를 개별 계산합니다. GPU를 다른 작업과 공유하며 계산이 끝나는 대로 시뮬레이션을 진행합니다.")));
  for(const TCHAR* Name:{TEXT("ParticleModeFormal"),TEXT("ParticleModeSimplified")})if(auto* B=Cast<UButton>(W->GetWidgetFromName(Name))){const bool Selected=(FString(Name)==TEXT("ParticleModeFormal"))==(ParticleModeDraft==EPlantSimulationMode::Formal);auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(Selected?FLinearColor(.42f,.76f,.91f):FLinearColor(.83f,.90f,.95f),6.f);Style.Hovered=FSlateRoundedBoxBrush(FLinearColor(.65f,.82f,.93f),6.f);Style.Pressed=FSlateRoundedBoxBrush(FLinearColor(.42f,.70f,.85f),6.f);Style.NormalPadding=Style.PressedPadding=FMargin(12,12);B->SetStyle(Style);B->SetIsEnabled(A&&!S->WebOwnsControl());}
 }
 Label(TEXT("ChargeCommonDiameter"),TEXT("개수와 지름은 초기 장입에 적용됩니다. 이번에 보낼 양은 배치 레시피에서 정하세요."));
 Label(TEXT("ChargeTotal"),TEXT("편집 합계 ")+(Valid?FString::Printf(TEXT("%d개"),Sum):FString(TEXT("확인 필요")))+TEXT(" · 적용 합계 ")+(Counts.Num()==ParticleCountFields.Num()?FString::Printf(TEXT("%d개"),AppliedSum):FString(TEXT("미확인"))));
 const FString Why=S->WebOwnsControl()?S->LocalOperatorReason():S->ParticleChargeReason();
 Label(TEXT("ParticleSettingsMessage"),Why.IsEmpty()?ParticleSettingsMessage:Why);
 if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ParticleApply"))))B->SetIsEnabled(Valid&&Why.IsEmpty());
 const auto Next=S->ScaleNext();
 const FString ScaleWhy=S->WebOwnsControl()?S->LocalOperatorReason():S->ScaleActionReason(Next,Now);
 Label(TEXT("ScaleStatus"),S->ScaleStatus(Now)+(S->WebOwnsControl()?TEXT(" · ")+ScaleWhy:FString()));
 if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ScaleAdvance")))){
  const TCHAR* Caption=Next==TEXT("scale_zero")?TEXT("빈 호퍼 0 g 확인"):Next==TEXT("scale_load")?TEXT("가상 표준 추 100 g 올리기"):Next==TEXT("scale_remove")?TEXT("기준값 비교 · 추 제거"):TEXT("0 g 복귀 확인");
  CastChecked<UTextBlock>(B->GetContent())->SetText(FText::FromString(Caption));B->SetIsEnabled(ScaleWhy.IsEmpty());
 }
 if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ScaleCancel"))))B->SetIsEnabled(!S->WebOwnsControl()&&S->ScaleActionReason(TEXT("scale_cancel"),Now).IsEmpty());
}
void UProcessControlUI::AdvanceScaleCheck(){
 if(auto* S=Service.Get()){FString Why;S->StepScale(S->ScaleNext(),Why);Refresh();}
}
void UProcessControlUI::CancelScaleCheck(){
 if(auto* S=Service.Get()){FString Why;S->StepScale(TEXT("scale_cancel"),Why);Refresh();}
}
