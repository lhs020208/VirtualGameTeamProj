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
#include "Components/ExpandableArea.h"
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
 auto Text=[&](const FString& V,const TCHAR* N=TEXT("")){auto* T=Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(),N);auto F=T->GetFont();F.Size=17;T->SetFont(F);T->SetColorAndOpacity(FLinearColor(.035f,.075f,.12f));T->SetText(FText::FromString(V));T->SetAutoWrapText(true);return T;};
 ParticleSettingsPanel=Tree->ConstructWidget<UBorder>(UBorder::StaticClass(),TEXT("ParticleSettingsPanel"));ParticleSettingsPanel->SetPadding(FMargin(12,8));ParticleSettingsPanel->SetBrushColor(FLinearColor(.95f,.97f,.985f));
 auto* Slot=Root->AddChildToCanvas(ParticleSettingsPanel);Slot->SetAnchors(FAnchors(0,0,1,1));Slot->SetOffsets(FMargin(20,230,20,166));Slot->SetZOrder(60);
 auto* Box=Tree->ConstructWidget<UVerticalBox>();ParticleSettingsPanel->SetContent(Box);
 Box->AddChildToVerticalBox(Text(TEXT("여기서는 호퍼에 처음 담을 양을 정합니다. 이번 배치에서 보낼 양은 ② 레시피 목표에서 정합니다.")));
 auto* Modes=Tree->ConstructWidget<UHorizontalBox>();Box->AddChildToVerticalBox(Modes);
 auto ModeButton=[&](const TCHAR* N,const TCHAR* Caption){auto* B=Tree->ConstructWidget<UButton>(UButton::StaticClass(),N);ProcessDisplay::MouseOnly(B);B->AddChild(Text(Caption));auto* S=Modes->AddChildToHorizontalBox(B);S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));S->SetPadding(FMargin(0,0,8,0));return B;};
 ModeButton(TEXT("ParticleModeFormal"),TEXT("정식 시뮬레이션 · OpenCL"))->OnClicked.AddDynamic(this,&UProcessControlUI::SelectFormalSimulation);
 ModeButton(TEXT("ParticleModeSimplified"),TEXT("간이 시뮬레이션"))->OnClicked.AddDynamic(this,&UProcessControlUI::SelectSimplifiedSimulation);
 Modes->AddChildToHorizontalBox(Text(TEXT(""),TEXT("ParticleModeStatus")))->SetVerticalAlignment(VAlign_Center);
 auto* Scroll=Tree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(),TEXT("ParticleRowsScroll"));
 Box->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
 auto* Rows=Tree->ConstructWidget<UVerticalBox>();Scroll->AddChild(Rows);
 auto* S=Service.Get();const int32 Count=S&&S->State.Snapshot.InitialSupplierCounts.Num()==3?3:6;
 for(int32 I=0;I<Count;++I){auto* Row=Tree->ConstructWidget<UHorizontalBox>();Rows->AddChildToVerticalBox(Row)->SetPadding(FMargin(0,6));Row->AddChildToHorizontalBox(Text(FString::Printf(TEXT("공급 %c   처음 담을 개수  "),'A'+I)))->SetVerticalAlignment(VAlign_Center);
  FString N=FString::Printf(TEXT("ParticleCount%d"),I);auto* Input=Tree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),FName(*N));Row->AddChildToHorizontalBox(Input)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
  auto* Field=NewObject<UProcessNumericField>(this);Field->Attach(W,*N,TEXT("개"),1,0,100000);ParticleCountFields.Add(Field);
  const FString D=FString::Printf(TEXT("ParticleDiameter%d"),I);
  Row->AddChildToHorizontalBox(Text(TEXT("  입자 지름  ")));
  auto* Diameter=Tree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),FName(*D));
  Row->AddChildToHorizontalBox(Diameter)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
  auto* Size=NewObject<UProcessNumericField>(this);Size->Attach(W,*D,TEXT("mm"),.1,2,20);ParticleDiameterFields.Add(Size);
  Rows->AddChildToVerticalBox(Text(TEXT(""),*FString::Printf(TEXT("ChargeComparison%d"),I)));
  Rows->AddChildToVerticalBox(Text(TEXT(""),*FString::Printf(TEXT("ChargeDirty%d"),I)));
 }
 auto Button=[&](UHorizontalBox* Bar,const TCHAR* N,const TCHAR* Caption){
  auto* B=Tree->ConstructWidget<UButton>(UButton::StaticClass(),N);ProcessDisplay::MouseOnly(B);
  B->AddChild(Text(Caption));auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(FLinearColor(.68f,.86f,.94f),6.f);
  Style.NormalPadding=Style.PressedPadding=FMargin(10,6);B->SetStyle(Style);
  Bar->AddChildToHorizontalBox(B)->SetPadding(FMargin(0,0,8,0));return B;
 };
 auto* Options=Tree->ConstructWidget<UHorizontalBox>();Box->AddChildToVerticalBox(Options);
 Button(Options,TEXT("ParticleClearDraft"),TEXT("전체 0개 입력"))->OnClicked.AddDynamic(this,&UProcessControlUI::ClearParticleDraft);
 Button(Options,TEXT("ConfirmExistingCharge"),TEXT("현재 장입으로 ② 이번 배치 목표 설정"))->OnClicked.AddDynamic(this,&UProcessControlUI::OpenRecipeSettings);
 Button(Options,TEXT("ParticleSettingsClose"),TEXT("공정 화면으로 돌아가기"))->OnClicked.AddDynamic(this,&UProcessControlUI::ToggleParticleSettings);
 Options->AddChildToHorizontalBox(Text(TEXT(""),TEXT("ChargeTotal")))->SetVerticalAlignment(VAlign_Center);
 auto* Scale=Tree->ConstructWidget<UExpandableArea>();Box->AddChildToVerticalBox(Scale);
 const FLinearColor ScaleInk(.035f,.075f,.12f);
 auto Disclosure=Scale->GetStyle();
 Disclosure.CollapsedImage.TintColor=Disclosure.ExpandedImage.TintColor=ScaleInk;
 Scale->SetStyle(Disclosure);
 Scale->SetBorderBrush(FSlateRoundedBoxBrush(FLinearColor(.90f,.95f,.98f),5.f));
 Scale->SetHeaderPadding(FMargin(10,6));
 Scale->SetAreaPadding(FMargin(10,4));
 Scale->SetContentForSlot(TEXT("Header"),Text(TEXT("칭량호퍼 저울 점검 (선택)")));
 auto* ScaleBody=Tree->ConstructWidget<UVerticalBox>();Scale->SetContentForSlot(TEXT("Body"),ScaleBody);
 ScaleBody->AddChildToVerticalBox(Text(TEXT("빈 호퍼 0 g 확인 → 가상 추 100 g 확인 → 추 제거 후 0 g 확인")));
 auto* ScaleBar=Tree->ConstructWidget<UHorizontalBox>();ScaleBody->AddChildToVerticalBox(ScaleBar);
 Button(ScaleBar,TEXT("ScaleAdvance"),TEXT("빈 호퍼 0 g 확인"))->OnClicked.AddDynamic(this,&UProcessControlUI::AdvanceScaleCheck);
 Button(ScaleBar,TEXT("ScaleCancel"),TEXT("계량 확인 취소"))->OnClicked.AddDynamic(this,&UProcessControlUI::CancelScaleCheck);
 ScaleBar->AddChildToHorizontalBox(Text(TEXT(""),TEXT("ScaleStatus")))->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
 auto* Footer=Tree->ConstructWidget<UHorizontalBox>();Box->AddChildToVerticalBox(Footer)->SetPadding(FMargin(0,4));
 Button(Footer,TEXT("ParticleApply"),TEXT("초기 장입 적용·초기화"))->OnClicked.AddDynamic(this,&UProcessControlUI::ApplyParticleSettings);
 Footer->AddChildToHorizontalBox(Text(TEXT("적용하면 입자를 다시 배치하고 해석 시간이 0초가 됩니다.")))->SetVerticalAlignment(VAlign_Center);
 Box->AddChildToVerticalBox(Text(TEXT(""),TEXT("ParticleSettingsMessage")));
 ParticleSettingsPanel->SetVisibility(ESlateVisibility::Collapsed);
}
void UProcessControlUI::ToggleParticleSettings(){
 EnterSettingsView();
 ParticleSettingsOpen=!ParticleSettingsOpen;
 if(ParticleSettingsOpen){RecipeOpen=false;OperatorDetailsOpen=false;auto* S=Service.Get();auto Counts=S?S->State.Snapshot.InitialSupplierCounts:TArray<int32>();
  auto* A=S?S->GetSource():nullptr;
  ParticleModeDraft=A?A->SimulationMode:EPlantSimulationMode::Formal;
  for(int I=0;I<ParticleCountFields.Num();++I){ParticleCountFields[I]->Input->SetText(FText::FromString(Counts.IsValidIndex(I)?FString::FromInt(Counts[I]):FString()));ParticleCountFields[I]->Touched=false;}
  const auto Sizes=S?S->LoadedDiametersMm():TArray<double>();
  for(int I=0;I<ParticleDiameterFields.Num();++I){auto* F=ParticleDiameterFields[I].Get();
   F->Input->SetText(FText::FromString(Sizes.IsValidIndex(I)?ProcessDisplay::Exact(Sizes[I]):FString()));F->Touched=false;
  }
  if(PendingChargeEpoch<0)ParticleSettingsMessage.Empty();
  if(auto* Scroll=Cast<UScrollBox>(Widget->GetWidgetFromName(TEXT("ParticleRowsScroll"))))Scroll->ScrollToStart();
 }Refresh();
}
void UProcessControlUI::SelectFormalSimulation(){ParticleModeDraft=EPlantSimulationMode::Formal;ParticleSettingsMessage=TEXT("정식 시뮬레이션을 선택했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::SelectSimplifiedSimulation(){ParticleModeDraft=EPlantSimulationMode::Simplified;ParticleSettingsMessage=TEXT("간이 시뮬레이션을 선택했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::ClearParticleDraft(){for(auto F:ParticleCountFields){F->Input->SetText(FText::FromString(TEXT("0")));F->Touched=true;}ParticleSettingsMessage=TEXT("0개를 입력했습니다. 적용 버튼을 눌러 초기화하세요.");Refresh();}
void UProcessControlUI::ApplyParticleSettings(){
 TArray<int32> Counts;
 for(auto F:ParticleCountFields){int32 V=0;if(!DraftCount(F->Input->GetText().ToString(),V)){ParticleSettingsMessage=TEXT("호퍼별로 0~100000 사이의 정수를 입력하세요.");Refresh();return;}Counts.Add(V);}
 TArray<double> Diameters;
 for(const auto& F:ParticleDiameterFields){
  double Mm=0;
  if(!ProcessDisplay::Parse(F->Input->GetText().ToString(),Mm)||!ProcessRecipe::ValidDiameter(Mm)){ParticleSettingsMessage=TEXT("입자 지름은 2 mm 이상 20 mm 미만입니다.");Refresh();return;}
  Diameters.Add(Mm);
 }
 if(PendingChargeEpoch>=0)return;
 if(auto* S=Service.Get()){
  const int64 PreviousEpoch=S->State.Snapshot.Epoch;
  if(S->ApplyParticleSettings(Counts,ParticleModeDraft,ParticleSettingsMessage,Diameters)){
   PendingChargeEpoch=PreviousEpoch+1;
   PendingChargeCounts=Counts;PendingChargeSizes=Diameters;
  }
 }else ParticleSettingsMessage=TEXT("연결된 설비가 없습니다.");
 Refresh();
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
  for(const TCHAR* Name:{TEXT("ParticleModeFormal"),TEXT("ParticleModeSimplified")})if(auto* B=Cast<UButton>(W->GetWidgetFromName(Name))){const bool Selected=(FString(Name)==TEXT("ParticleModeFormal"))==(ParticleModeDraft==EPlantSimulationMode::Formal);auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(Selected?FLinearColor(.42f,.76f,.91f):FLinearColor(.83f,.90f,.95f),6.f);Style.Hovered=FSlateRoundedBoxBrush(FLinearColor(.65f,.82f,.93f),6.f);Style.Pressed=FSlateRoundedBoxBrush(FLinearColor(.42f,.70f,.85f),6.f);Style.NormalPadding=Style.PressedPadding=FMargin(8,3);B->SetStyle(Style);B->SetIsEnabled(A&&!S->WebOwnsControl());}
 const double Now=FPlatformTime::Seconds();
 const auto& Counts=S->State.Snapshot.InitialSupplierCounts;
 auto Label=[&](const FString& Name,const FString& Value){
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(FName(*Name))))T->SetText(FText::FromString(Value));
 };
 const auto Sizes=S->LoadedDiametersMm();
 const auto& Snapshot=S->State.Snapshot;
 const bool Fresh=S->State.Connected&&Snapshot.Validity==EPlantValueValidity::Valid&&Now-Snapshot.PublishedWallSeconds<=2;
 if(PendingChargeEpoch>=0){
  if(!A||Snapshot.Epoch>PendingChargeEpoch||!Snapshot.Error.IsEmpty()){
   PendingChargeEpoch=-1;ParticleSettingsMessage=TEXT("장입 결과 미확인 · 설비 연결과 현재 장입값을 확인하세요.");
  }else if(Fresh&&Snapshot.Epoch==PendingChargeEpoch&&Sizes.Num()==PendingChargeSizes.Num()){
   bool Matches=Counts==PendingChargeCounts;
   for(int I=0;I<Sizes.Num();++I)Matches&=FMath::IsNearlyEqual(Sizes[I],PendingChargeSizes[I],0.000002);
   PendingChargeEpoch=-1;
   if(!Matches)ParticleSettingsMessage=TEXT("장입 결과 불일치 · 호퍼별 적용값을 확인하세요.");
   else if(!ParticleSettingsMessage.Contains(TEXT("저장에 실패")))ParticleSettingsMessage=TEXT("적용 완료 · 해석기에서 개수와 지름을 확인했습니다.");
  }
 }
 int32 Sum=0,AppliedSum=0;bool Valid=true;
 for(int32 I=0;I<ParticleCountFields.Num();++I){
  auto* F=ParticleCountFields[I].Get();int32 V=0;
  auto* Size=ParticleDiameterFields[I].Get();
  auto Sync=[](UProcessNumericField* Field,const FString& Value){
   if(!Field->Touched&&!Field->Input->HasKeyboardFocus()&&Field->Input->GetText().ToString()!=Value){
    Field->Input->SetText(FText::FromString(Value));Field->Touched=false;
   }
  };
  if(Fresh&&Counts.IsValidIndex(I))Sync(F,FString::FromInt(Counts[I]));
  if(Fresh&&Sizes.IsValidIndex(I))Sync(Size,ProcessDisplay::Exact(Sizes[I]));
  const bool Integer=DraftCount(F->Input->GetText().ToString(),V);
  if(Integer)Sum+=V;else Valid=false;
  if(Counts.IsValidIndex(I))AppliedSum+=Counts[I];
  F->Refresh(Counts.IsValidIndex(I)?Counts[I]:0,Counts.IsValidIndex(I),Integer?FString():TEXT("0~100,000개 정수를 입력하세요."));
  double Mm=0;
  const bool Good=ProcessDisplay::Parse(Size->Input->GetText().ToString(),Mm)&&ProcessRecipe::ValidDiameter(Mm);
  if(!Good)Valid=false;
  Size->Refresh(Sizes.IsValidIndex(I)?Sizes[I]:0,Sizes.IsValidIndex(I),Good?FString():TEXT("2 mm 이상 20 mm 미만"));
  Label(FString::Printf(TEXT("ChargeComparison%d"),I),S->ChargeComparison(I,Now));
  FString Summary;
  if(Integer&&Good&&Counts.IsValidIndex(I)&&Sizes.IsValidIndex(I)&&(V!=Counts[I]||Mm!=Sizes[I])){
   Summary=FString::Printf(TEXT("미적용 · 공급 %c 변경 예정 · %d → %d개 / %s → %s mm"),'A'+I,Counts[I],V,*ProcessDisplay::Number(Sizes[I]),*ProcessDisplay::Number(Mm));
  }
  auto* Dirty=CastChecked<UTextBlock>(W->GetWidgetFromName(*FString::Printf(TEXT("ChargeDirty%d"),I)));
  Dirty->SetText(FText::FromString(Summary));
  Dirty->SetVisibility(Summary.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
 }
 Label(TEXT("ChargeTotal"),TEXT("편집 합계 ")+(Valid?FString::Printf(TEXT("%d개"),Sum):FString(TEXT("확인 필요")))+TEXT(" · 적용 합계 ")+(Counts.Num()==ParticleCountFields.Num()?FString::Printf(TEXT("%d개"),AppliedSum):FString(TEXT("미확인"))));
 const FString Why=S->WebOwnsControl()?S->LocalOperatorReason():S->ParticleChargeReason();
 const FString Feedback=PendingChargeEpoch>=0?TEXT("적용 중 · 새 장입값 확인 중"):!Valid?TEXT("입력 오류 · 표시된 호퍼의 개수 또는 지름을 수정하세요."):ParticleSettingsMessage;
 Label(TEXT("ParticleSettingsMessage"),Feedback+(Why.IsEmpty()?FString():TEXT("  ")+Why));
 if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ParticleApply"))))B->SetIsEnabled(Valid&&Why.IsEmpty()&&PendingChargeEpoch<0);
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
