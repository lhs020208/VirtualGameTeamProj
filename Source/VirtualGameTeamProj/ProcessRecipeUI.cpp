#include "ProcessControlUI.h"
#include "ProcessOperatingReadout.h"
#include "ProcessControlService.h"
#include "ProcessDisplay.h"
#include "ProcessPlantBinding.h"
#include "ProcessGrainTargetInput.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/CheckBox.h"
#include "ProcessComboBox.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include <cstdlib>
#include <limits>

namespace {
FString TextOf(UUserWidget* W,const TCHAR* N){auto* I=Cast<UEditableTextBox>(W->GetWidgetFromName(N));return I?I->GetText().ToString():FString();}
double NumberOf(UUserWidget* W,const TCHAR* N){const FString T=TextOf(W,N).TrimStartAndEnd();FTCHARToUTF8 B(*T);char* End=nullptr;double V=std::strtod(B.Get(),&End);return T.IsEmpty()||End==B.Get()||!End||*End?std::numeric_limits<double>::quiet_NaN():V;}
bool Checked(UUserWidget* W,const TCHAR* N){auto* C=Cast<UCheckBox>(W->GetWidgetFromName(N));return C&&C->IsChecked();}
void Label(UUserWidget* W,const TCHAR* N,const FString& V){if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(N)))T->SetText(FText::FromString(V));}
}
void UProcessControlUI::BuildRecipeControls(UCanvasPanel* Root)
{
 auto* W=Widget.Get();auto* S=Service.Get();if(!W||!S||!Root)return;
 auto Text=[&](const TCHAR* N,const FString& V){auto* T=W->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(),N);auto F=T->GetFont();F.Size=16;T->SetFont(F);T->SetColorAndOpacity(FLinearColor(.025f,.055f,.09f));T->SetAutoWrapText(true);T->SetText(FText::FromString(V));return T;};
 auto Button=[&](const TCHAR* N,const TCHAR* V){auto* B=W->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(),N);B->AddChild(Text(TEXT(""),V));auto Style=B->GetStyle();Style.Normal=FSlateRoundedBoxBrush(FLinearColor(.76f,.88f,.94f),6);Style.NormalPadding=Style.PressedPadding=FMargin(10,7);B->SetStyle(Style);return B;};
 auto* Toggle=Button(TEXT("RecipeToggle"),TEXT("레시피"));GlobalControls->AddChildToHorizontalBox(Toggle)->SetPadding(FMargin(4,0));Toggle->OnClicked.AddDynamic(this,&UProcessControlUI::ToggleRecipes);
 RecipePanel=W->WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),TEXT("RecipePanel"));RecipePanel->SetBrushColor(FLinearColor(.94f,.97f,.98f,1));RecipePanel->SetPadding(FMargin(16));
 auto* Canvas=Root->AddChildToCanvas(RecipePanel);Canvas->SetAnchors(FAnchors(0,0,1,1));Canvas->SetOffsets(FMargin(20,72,20,20));Canvas->SetZOrder(30);
 auto* All=W->WidgetTree->ConstructWidget<UVerticalBox>();RecipePanel->SetContent(All);
 auto* Header=W->WidgetTree->ConstructWidget<UHorizontalBox>();All->AddChildToVerticalBox(Header);
 Header->AddChildToHorizontalBox(Text(TEXT("RecipeTitle"),TEXT("이번 배치에 사용할 호퍼와 투입 순서")))->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
 auto* Close=Button(TEXT("RecipeClose"),TEXT("공정 화면으로"));Header->AddChildToHorizontalBox(Close);Close->OnClicked.AddDynamic(this,&UProcessControlUI::CloseRecipes);
 All->AddChildToVerticalBox(Text(TEXT("RecipeNotice"),TEXT("불러오기는 편집값만 바꿉니다. 전체 검증 후 적용하고, 시작 버튼으로 실행합니다. 원료 이름은 표시용이며 호퍼 매핑·물성은 바뀌지 않습니다.")))->SetPadding(FMargin(0,6));
 auto* Scroll=W->WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(),TEXT("RecipeScroll"));All->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
 auto* P=W->WidgetTree->ConstructWidget<UVerticalBox>();Scroll->AddChild(P);
 auto Input=[&](const TCHAR* N,const TCHAR* Caption,UHorizontalBox* Row=nullptr,float Weight=1){
  auto* Col=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),FName(*(FString(N)+TEXT("Column"))));if(Row){auto* Slot=Row->AddChildToHorizontalBox(Col);FSlateChildSize Size(ESlateSizeRule::Fill);Size.Value=Weight;Slot->SetSize(Size);Slot->SetPadding(FMargin(3,0));}else P->AddChildToVerticalBox(Col)->SetPadding(FMargin(0,4));
  Col->AddChildToVerticalBox(Text(FString(N).EndsWith(TEXT("Count"))?*(FString(N)+TEXT("Label")):TEXT(""),Caption));const FString Field(N);
  const bool IsTarget=Field.StartsWith(TEXT("RecipeTarget"))||(Field.StartsWith(TEXT("FeedSlot"))&&Field.Contains(TEXT("Target")));
  UEditableTextBox* I=nullptr;
  if(IsTarget){
   auto* Dose=W->WidgetTree->ConstructWidget<UProcessGrainTargetInput>(UProcessGrainTargetInput::StaticClass(),N);
   Dose->Edited.BindWeakLambda(this,[this,Field](){
    if(RecipeFilling)return;
    if(Field.EndsWith(TEXT("Count"))){CountBasedFields.Add(Field.LeftChop(5));DiameterEdited=true;}
    else CountBasedFields.Remove(Field);
    RecipeTextChanged(FText());
   });
   Dose->BindEditing();I=Dose;
  }else{
   I=W->WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),N);
   if(Field!=TEXT("RecipeName"))I->OnTextChanged.AddDynamic(this,&UProcessControlUI::RecipeTextChanged);
  }
  auto Style=I->GetWidgetStyle();auto F=Style.TextStyle.Font;F.Size=18;Style.SetFont(F);Style.SetForegroundColor(FLinearColor(.025f,.055f,.09f));I->SetWidgetStyle(Style);Col->AddChildToVerticalBox(I);
 };
 Input(TEXT("RecipeFeedWeigher"),TEXT("공급 → WH-101 · 받는 칭량호퍼 목표 압력 (모든 공급 행 공통, kPa(g))"));
 for(int32 Slot=0;Slot<6;++Slot){
  const FString Key=FString::Printf(TEXT("FeedSlot%d"),Slot);
  auto* Row=W->WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),FName(*Key));P->AddChildToVerticalBox(Row);
  Row->AddChildToHorizontalBox(Text(TEXT(""),*FString::Printf(TEXT("%d번째 투입"),Slot+1)));
  auto Options=[&](const FString& Suffix,const TArray<FString>& Items){
   auto* Box=W->WidgetTree->ConstructWidget<UComboBoxString>(UProcessComboBox::StaticClass(),FName(*(Key+Suffix)));
   for(const auto& Item:Items)Box->AddOption(Item);
   Box->SetSelectedIndex(0);Box->OnSelectionChanged.AddDynamic(this,&UProcessControlUI::RecipeModeChanged);Row->AddChildToHorizontalBox(Box);
  };
  Options(TEXT("Hopper"),{TEXT("미지정"),TEXT("A"),TEXT("B"),TEXT("C"),TEXT("D"),TEXT("E"),TEXT("F")});
  Options(TEXT("Amount"),{TEXT("목표량"),TEXT("전량")});
  Options(TEXT("Role"),{TEXT("일반 원료"),TEXT("첨가제"),TEXT("원료 · 미사용"),TEXT("첨가제 · 미사용")});
  Input(*(Key+TEXT("Name")),TEXT("표시명"),Row,2);Input(*(Key+TEXT("TargetCount")),TEXT("목표 입자 수 (개)"),Row);Input(*(Key+TEXT("Target")),TEXT("목표 g"),Row);Input(*(Key+TEXT("Tolerance")),TEXT("허용오차 ± (g)"),Row);
  auto* Dock=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),FName(*(Key+TEXT("PressureDock"))));
  P->AddChildToVerticalBox(Text(*(Key+TEXT("GoalSummary")),TEXT("")));
  P->AddChildToVerticalBox(Dock);
  P->AddChildToVerticalBox(Text(*(Key+TEXT("PressurePair")),TEXT("")));

 }
 auto* FaultToggle=Button(TEXT("ExceptionToggle"),TEXT("예외 상황 시험 (선택)"));
 P->AddChildToVerticalBox(FaultToggle);FaultToggle->OnClicked.AddDynamic(this,&UProcessControlUI::ToggleRecipeException);
 auto* Fault=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),TEXT("ExceptionBody"));
 P->AddChildToVerticalBox(Fault);Fault->SetVisibility(ESlateVisibility::Collapsed);
 auto* Spheres=W->WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),TEXT("FaultSpheres40mm"));
 Spheres->AddChild(Text(TEXT(""),TEXT("40 mm 구 장입 · 공급 A·B에 1개씩 (간이 시뮬레이션)")));
 Spheres->OnCheckStateChanged.AddDynamic(this,&UProcessControlUI::SphereExceptionChanged);
 Fault->AddChildToVerticalBox(Spheres);
 Fault->AddChildToVerticalBox(Text(TEXT("SphereStatus"),TEXT("")));
 auto Choice=[&](const TCHAR* Name,const TCHAR* Title,const TArray<FString>& Items){
  auto* Column=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),FName(*(FString(Name)+TEXT("Column"))));
  Fault->AddChildToVerticalBox(Column);Column->AddChildToVerticalBox(Text(TEXT(""),Title));
  auto* Box=W->WidgetTree->ConstructWidget<UComboBoxString>(UProcessComboBox::StaticClass(),Name);
  for(const auto& Item:Items)Box->AddOption(Item);
  Box->SetSelectedIndex(0);Column->AddChildToVerticalBox(Box);
  Box->OnSelectionChanged.AddDynamic(this,&UProcessControlUI::RecipeModeChanged);
  Column->AddChildToVerticalBox(Text(*(FString(Name)+TEXT("Error")),TEXT("")));
 };
 const TArray<FString> Sources={TEXT("공급 A"),TEXT("공급 B"),TEXT("공급 C"),TEXT("공급 D"),TEXT("공급 E"),TEXT("공급 F")};
 Choice(TEXT("FaultKind"),TEXT("밸브·압력 고장"),{TEXT("밸브·압력 고장 없음"),TEXT("밸브가 예기치 않게 열림"),TEXT("공급 압력 급락")});
 Choice(TEXT("FaultSource"),TEXT("발생 조건 · 이번에 계량하는 공급원"),Sources);
 Choice(TEXT("FaultTarget"),TEXT("고장 대상 공급호퍼"),Sources);
 Fault->AddChildToVerticalBox(Text(TEXT("FaultValveTarget"),TEXT("고장 대상 · WH-101 출구 VT")));
 auto FaultNumber=[&](const TCHAR* Name,const TCHAR* Caption){
  Input(Name,Caption);
  auto* Col=CastChecked<UVerticalBox>(W->GetWidgetFromName(*(FString(Name)+TEXT("Column"))));
  Col->RemoveFromParent();Fault->AddChildToVerticalBox(Col);
  Col->AddChildToVerticalBox(Text(*(FString(Name)+TEXT("Error")),TEXT("")));
 };
 FaultNumber(TEXT("FaultArrivals"),TEXT("이번 원료의 WH-101 도착 개수 이상 (개)"));
 FaultNumber(TEXT("FaultDuration"),TEXT("고장 지속 시간 (해석초)"));
 FaultNumber(TEXT("FaultPressure"),TEXT("고장 중 적용할 압력 (kPa(g))"));
 Fault->AddChildToVerticalBox(Text(TEXT("FaultPreview"),TEXT("예외 상황 없음")));
 auto* FileRow=W->WidgetTree->ConstructWidget<UHorizontalBox>();P->AddChildToVerticalBox(FileRow)->SetPadding(FMargin(0,5));
 auto* Files=W->WidgetTree->ConstructWidget<UComboBoxString>(UProcessComboBox::StaticClass(),TEXT("RecipeFileList"));Files->SetMaxListHeight(220);FileRow->AddChildToHorizontalBox(Files)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));Files->OnSelectionChanged.AddDynamic(this,&UProcessControlUI::RecipeSelectionChanged);
 auto* Load=Button(TEXT("RecipeLoad"),TEXT("선택 레시피 불러오기"));FileRow->AddChildToHorizontalBox(Load)->SetPadding(FMargin(8,0));Load->OnClicked.AddDynamic(this,&UProcessControlUI::LoadSelectedRecipe);
 auto* Copy=Button(TEXT("RecipeCopyApplied"),TEXT("현재 적용값을 편집으로"));FileRow->AddChildToHorizontalBox(Copy);Copy->OnClicked.AddDynamic(this,&UProcessControlUI::CopyAppliedRecipe);
 P->AddChildToVerticalBox(Text(TEXT("CommonGrainDiameter"),TEXT("호퍼별 장입 지름 확인 중")));
 auto* NewCharge=Button(TEXT("NewParticleCharge"),TEXT("초기 장입 설정 열기"));
 P->AddChildToVerticalBox(NewCharge);NewCharge->OnClicked.AddDynamic(this,&UProcessControlUI::NewParticleCharge);
 auto Check=[&](const TCHAR* N,const TCHAR* Caption,bool Draft){auto* C=W->WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(),N);C->AddChild(Text(TEXT(""),Caption));P->AddChildToVerticalBox(C)->SetPadding(FMargin(0,5));if(Draft)C->OnCheckStateChanged.AddDynamic(this,&UProcessControlUI::RecipeCheckChanged);return C;};
 Check(TEXT("RecipeScheduled"),TEXT("예약 ON · 끄면 초기 투입(혼합 전) / ON·0초는 미리 준비 후 혼합 시작 직후 투입"),true);
 auto* MixRow=W->WidgetTree->ConstructWidget<UHorizontalBox>();P->AddChildToVerticalBox(MixRow)->SetPadding(FMargin(0,5));
 Input(TEXT("RecipeDelay"),TEXT("혼합 실제 시작 후 투입 N (해석초)"),MixRow);Input(TEXT("RecipeRPM"),TEXT("혼합 목표 RPM (0 초과 30 이하)"),MixRow);Input(TEXT("RecipeMixSeconds"),TEXT("혼합 시간 (해석초)"),MixRow);
 P->AddChildToVerticalBox(Text(TEXT("RecipePressureTitle"),TEXT("05  단계별 호퍼 목표 압력")))->SetPadding(FMargin(0,18,0,6));
 P->AddChildToVerticalBox(Text(TEXT("RecipePressureFixed"),TEXT("단계 시작 시 적용할 게이지압 · 실시간 조절값은 저장되지 않습니다.")));
 auto* OtherSources=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),TEXT("OtherSourcePressures"));
 P->AddChildToVerticalBox(OtherSources);
 OtherSources->AddChildToVerticalBox(Text(TEXT("OtherSourcePressureTitle"),TEXT("이번 투입 순서에 없는 공급호퍼 기준값")));
 for(int I=0;I<6;++I){
  const FString Id=FString::Printf(TEXT("RecipeSourcePressure%d"),I);
  Input(*Id,*FString::Printf(TEXT("보내는 공급 %c 목표 압력 (kPa(g))"),'A'+I));
  auto* Column=W->GetWidgetFromName(*(Id+TEXT("Column")));
  Column->RemoveFromParent();OtherSources->AddChildToVerticalBox(Column);
 }
 Input(TEXT("RecipeFeedReceiver"),TEXT("공급 중 RH-201 수취호퍼 흡입 압력 (경로 외 설정 · 0 kPa(g) = 대기압 · −1 kPa(g) = 모델의 최대 흡입 설정)"));
 auto* TransferRow=W->WidgetTree->ConstructWidget<UHorizontalBox>();P->AddChildToVerticalBox(TransferRow);
 Input(TEXT("RecipeTransferWeigher"),TEXT("WH-101 → RH-201 · 보내는 칭량호퍼 목표 압력 (kPa(g))"),TransferRow);
 Input(TEXT("RecipeReceiverPressure"),TEXT("RH-201 수취호퍼 흡입 압력 (kPa(g))"),TransferRow);
 P->AddChildToVerticalBox(Text(TEXT("RecipeTransferPair"),TEXT("")));
 P->AddChildToVerticalBox(Text(TEXT("RecipeSuctionHelp"),TEXT("0 kPa(g) = 대기압 · −1 kPa(g) = 모델의 최대 흡입 설정")));
 P->AddChildToVerticalBox(Text(TEXT("RecipeOrder"),TEXT("지원 순서 확인")))->SetPadding(FMargin(0,5));
 P->AddChildToVerticalBox(Text(TEXT("RecipeDraftState"),TEXT("편집값 · 아직 적용하지 않음")))->SetPadding(FMargin(0,5));
 Input(TEXT("RecipeName"),TEXT("파일 저장 이름 (선택)"));
 auto* Actions=W->WidgetTree->ConstructWidget<UHorizontalBox>();P->AddChildToVerticalBox(Actions)->SetPadding(FMargin(0,6));
 auto* Apply=Button(TEXT("RecipeApply"),TEXT("레시피 전체 검증·적용"));Actions->AddChildToHorizontalBox(Apply);Apply->OnClicked.AddDynamic(this,&UProcessControlUI::ApplyRecipeDraft);
 auto* Save=Button(TEXT("RecipeSaveNew"),TEXT("이 이름으로 새로 저장"));Actions->AddChildToHorizontalBox(Save)->SetPadding(FMargin(8,0));Save->OnClicked.AddDynamic(this,&UProcessControlUI::SaveNewRecipe);
 Check(TEXT("DiameterReview"),TEXT("호퍼별 장입 지름으로 환산된 이번 목표 개수와 g를 확인했습니다"),false);
 Check(TEXT("RecipeOverwriteConfirm"),TEXT("목록에서 선택한 같은 이름의 레시피를 덮어쓰겠습니다"),false);
 auto* Replace=Button(TEXT("RecipeOverwrite"),TEXT("선택 레시피 덮어쓰기"));P->AddChildToVerticalBox(Replace)->SetPadding(FMargin(0,4));Replace->OnClicked.AddDynamic(this,&UProcessControlUI::OverwriteSelectedRecipe);
 P->AddChildToVerticalBox(Text(TEXT("RecipeAppliedSummary"),TEXT("현재 적용값")))->SetPadding(FMargin(0,12));
 All->AddChildToVerticalBox(Text(TEXT("RecipeMessage"),TEXT("Saved/BatchRecipes · 호퍼별 전량 지원 · 이전 파일 호환 · 저장/불러오기/적용은 장비를 조작하지 않습니다.")))->SetPadding(FMargin(0,6));
 RefreshRecipeList();FillRecipeDraft(S->GetAppliedRecipe());RecipePanel->SetVisibility(ESlateVisibility::Collapsed);
}
bool UProcessControlUI::RecipeEditable()
{
 auto* S=Service.Get();if(S&&S->WebOwnsControl()){RecipeMessage=S->LocalOperatorReason();return false;}if(!S||Is3D()||S->AutoRun.State.Active||S->State.AutomationActive||S->State.IsStopping()){
  RecipeMessage=TEXT("실행/정지 처리 중 또는 3D 관찰 중에는 레시피를 변경하거나 불러올 수 없습니다. 현재 실행 설정을 유지합니다.");return false;
 }return true;
}
void UProcessControlUI::ToggleRecipes()
{
 if(!RecipeOpen){OpenRecipeSettings();return;}
 RecipeOpen=false;
 Refresh();
}
void UProcessControlUI::CloseRecipes(){EnterSettingsView();ReviewingStart=true;CloseViewPanels();Refresh();}
void UProcessControlUI::RecipeModeChanged(FString,ESelectInfo::Type){if(!RecipeFilling){SyncGrainTargets();RecipeDirty=true;RefreshRecipeControls();}}
void UProcessControlUI::RecipeSelectionChanged(FString,ESelectInfo::Type){if(RecipeFilling)return;if(auto* W=Widget.Get())if(auto* C=Cast<UCheckBox>(W->GetWidgetFromName(TEXT("RecipeOverwriteConfirm"))))C->SetIsChecked(false);}
void UProcessControlUI::NewParticleCharge(){
 if(!ParticleSettingsOpen)ToggleParticleSettings();
}
void UProcessControlUI::SyncGrainTargets(const FProcessRecipe* Loading)
{
 auto* W=Widget.Get();if(!W)return;
 TGuardValue<bool> Guard(RecipeFilling,true);
 if(Loading){CountBasedFields.Reset();DiameterEdited=!Loading->DiameterMm.IsEmpty();}
 const auto Sizes=Service.IsValid()?Service->LoadedDiametersMm():TArray<double>();
 for(int Row=0;Row<6;++Row){
  const FString Base=FString::Printf(TEXT("FeedSlot%dTarget"),Row), CountKey=Base+TEXT("Count");
  auto* Combo=Cast<UComboBoxString>(W->GetWidgetFromName(FName(*FString::Printf(TEXT("FeedSlot%dHopper"),Row))));
  const int I=Combo?Combo->GetSelectedIndex()-1:INDEX_NONE;
  if(I<0||I>=6)continue;
  const double Mm=Sizes.IsValidIndex(I)?Sizes[I]:0;
  auto* G=Cast<UEditableTextBox>(W->GetWidgetFromName(FName(*Base)));
  auto* N=Cast<UEditableTextBox>(W->GetWidgetFromName(FName(*CountKey)));
  if(!G||!N)continue;
  const FString CountText=N->GetText().ToString(),MassText=G->GetText().ToString();
  const double OneG=ProcessRecipe::GrainKg(Mm)*1000.;
  if(Loading){
   if(Loading->TargetCounts.IsValidIndex(I)&&Loading->TargetCounts[I]){
    CountBasedFields.Add(Base);N->SetText(FText::FromString(FString::FromInt(Loading->TargetCounts[I])));
   }
  }
  if(ProcessRecipe::ValidDiameter(Mm)){
   if(CountBasedFields.Contains(Base)){
    const double Count=NumberOf(W,*CountKey);
    if(Count>=1&&Count<=1000000&&Count==FMath::FloorToDouble(Count)){
     const FString New=ProcessDisplay::Exact(Count*OneG);
     if(New!=MassText)G->SetText(FText::FromString(New));
    }
   }else{
    const double Grams=NumberOf(W,*Base);
    const FString New=FMath::IsFinite(Grams)&&Grams>=0&&Grams/OneG<=MAX_int32?FString::FromInt(FMath::RoundToInt(Grams/OneG)):FString();
    if(CountText!=New)N->SetText(FText::FromString(New));
   }
  }
  if(auto* Caption=Cast<UTextBlock>(W->GetWidgetFromName(FName(*(CountKey+TEXT("Label"))))))
   Caption->SetText(FText::FromString(CountBasedFields.Contains(Base)?TEXT("목표 입자 수 (개)"):TEXT("예상 약 ")+N->GetText().ToString()+TEXT("개 · 개수 편집")));
  N->SetToolTipText(FText::FromString(CountBasedFields.Contains(Base)?TEXT("정확한 목표 개수"):TEXT("질량 기준 · 예상 약 ")+N->GetText().ToString()+TEXT("개")));

 }
}
void UProcessControlUI::RecipeTextChanged(const FText&){if(!RecipeFilling){SyncGrainTargets();RecipeDirty=true;RecipeSelectionChanged(FString(),ESelectInfo::Direct);}}
void UProcessControlUI::RecipeCheckChanged(bool){if(!RecipeFilling){RecipeDirty=true;RefreshRecipeControls();}}
void UProcessControlUI::RefreshRecipeList(const FString& SelectedFile)
{
 auto* W=Widget.Get();auto* C=W?Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeFileList"))):nullptr;if(!C)return;
 FString Keep=SelectedFile;const int32 Old=C->GetSelectedIndex()-1;if(Keep.IsEmpty()&&RecipeFiles.IsValidIndex(Old))Keep=RecipeFiles[Old].File;
 TGuardValue<bool> Filling(RecipeFilling,true);RecipeFiles=FProcessRecipeStore().List();C->ClearOptions();C->AddOption(TEXT("저장 레시피 선택(선택 사항)"));C->SetSelectedIndex(0);
 for(const auto& F:RecipeFiles)C->AddOption(F.Name+(F.Error.IsEmpty()?FString():TEXT(" · 파일 오류")));
 for(int I=0;I<RecipeFiles.Num();++I)if(RecipeFiles[I].File==Keep){C->SetSelectedIndex(I+1);break;}
}
void UProcessControlUI::SphereExceptionChanged(bool Enabled)
{
 auto* S=Service.Get();auto* W=Widget.Get();
 if(!S||!W||Enabled==S->SphereExceptionEnabled())return;
 if(S->SetSphereException(Enabled,RecipeMessage)&&Enabled){
  if(auto* Modes=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeExecutionMode"))))Modes->SetSelectedIndex(1);
 }
 Refresh();
}

void UProcessControlUI::ToggleRecipeException()
{
 if(auto* W=Widget.Get())if(auto* Panel=W->GetWidgetFromName(TEXT("ExceptionBody")))
  Panel->SetVisibility(Panel->GetVisibility()==ESlateVisibility::Collapsed?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
}
void UProcessControlUI::FillRecipeDraft(const FProcessRecipe& R)
{
 auto* W=Widget.Get();if(!W)return;TGuardValue<bool> Filling(RecipeFilling,true);
 auto Put=[&](const TCHAR* N,const FString& V){if(auto* I=Cast<UEditableTextBox>(W->GetWidgetFromName(N)))I->SetText(FText::FromString(V));};
 auto Num=[&](const TCHAR* N,double V,bool BlankZero=false){Put(N,BlankZero&&V==0?FString():ProcessDisplay::Exact(V));};
 const auto& Fault=R.Exception;
 auto Pick=[&](const TCHAR* N,int32 Index){if(auto* Box=Cast<UComboBoxString>(W->GetWidgetFromName(N)))Box->SetSelectedIndex(Index);};
 Pick(TEXT("FaultKind"),Fault.Kind.IsEmpty()?0:Fault.Kind==TEXT("vt_open")?1:2);
 Pick(TEXT("FaultSource"),Fault.Supplier);Pick(TEXT("FaultTarget"),Fault.Supplier);
 Num(TEXT("FaultArrivals"),Fault.Arrivals);Num(TEXT("FaultDuration"),Fault.DurationSeconds);
 Num(TEXT("FaultPressure"),Fault.PressurePa/1000.);
 Put(TEXT("RecipeName"),R.Name);
 for(int I=0;I<6;++I)Num(*FString::Printf(TEXT("RecipeSourcePressure%d"),I),(R.SupplierFeedPa.IsValidIndex(I)?R.SupplierFeedPa[I]:R.FeedPressurePa.X)/1000.);
 Num(TEXT("RecipeFeedWeigher"),R.FeedPressurePa.Y/1000.);
 Num(TEXT("RecipeFeedReceiver"),R.FeedPressurePa.Z/1000.);
 Num(TEXT("RecipeTransferWeigher"),R.TransferPressurePa.Y/1000.);
 Num(TEXT("RecipeReceiverPressure"),R.TransferPressurePa.Z/1000.);
 Num(TEXT("RecipeRPM"),R.TargetRPM,true);Num(TEXT("RecipeMixSeconds"),R.MixingSeconds,true);Num(TEXT("RecipeDelay"),R.DelaySeconds);
 const auto Entries=ProcessRecipe::OrderedEntries(R);
 for(const auto& Pair:TArray<TPair<FString,bool>>{{TEXT("RecipeScheduled"),R.Scheduled},{TEXT("RecipeOverwriteConfirm"),false}})if(auto* C=Cast<UCheckBox>(W->GetWidgetFromName(FName(*Pair.Key))))C->SetIsChecked(Pair.Value);
 for(int32 Slot=0;Slot<6;++Slot){
  const FString Key=FString::Printf(TEXT("FeedSlot%d"),Slot);
  const auto* E=Entries.IsValidIndex(Slot)?&Entries[Slot]:nullptr;
  auto Select=[&](const FString& Suffix,int32 Value){if(auto* Box=Cast<UComboBoxString>(W->GetWidgetFromName(FName(*(Key+Suffix)))))Box->SetSelectedIndex(Value);};
  Select(TEXT("Amount"),E&&E->FullStock?1:0);
  Select(TEXT("Hopper"),E?1+E->Supplier:0);Select(TEXT("Role"),E?(E->Additive?1:0)+(E->Enabled?0:2):0);
  const FString DefaultName=E?FString::Printf(TEXT("%s %c"),E->Additive?TEXT("첨가제"):TEXT("원료"),'A'+E->Supplier):FString();
  Put(*(Key+TEXT("Name")),E&&E->DisplayName!=DefaultName?E->DisplayName:FString());Num(*(Key+TEXT("Target")),E?E->TargetKg*1000:0);Num(*(Key+TEXT("Tolerance")),E?E->ToleranceKg*1000:0);
 }
 if(auto* Review=Cast<UCheckBox>(W->GetWidgetFromName(TEXT("DiameterReview"))))Review->SetIsChecked(false);
 SyncGrainTargets(&R);
 OriginalRecipeDraft=R;OriginalRecipeValid=true;OriginalRecipeText.Empty();
 for(int I=0;I<6;++I){const FString Field=FString::Printf(TEXT("RecipeSourcePressure%d"),I);OriginalRecipeText.Add(Field,TextOf(W,*Field));}
 for(const TCHAR* N:{TEXT("FaultPressure"),TEXT("RecipeRPM"),TEXT("RecipeMixSeconds"),TEXT("RecipeFeedWeigher"),TEXT("RecipeFeedReceiver"),TEXT("RecipeTransferWeigher"),TEXT("RecipeDelay"),TEXT("RecipeReceiverPressure")})OriginalRecipeText.Add(N,TextOf(W,N));
 RecipeDirty=false;RecipeLoadedPending=false;
}
bool UProcessControlUI::ReadRecipeDraft(FProcessRecipe& Out,FString& Error) const
{
 auto* W=Widget.Get();if(!W){Error=TEXT("레시피 화면 연결 없음");return false;}
 auto Native=[&](const TCHAR* N,double Original,double Scale){const FString* Text=OriginalRecipeText.Find(N);return OriginalRecipeValid&&Text&&*Text==TextOf(W,N)?Original:NumberOf(W,N)/Scale;};
 FProcessRecipe R;R.Mode=EProcessBatchMode::HopperSequence;R.Name=OriginalRecipeDraft.Name;
 const auto PreviousRows=ProcessRecipe::OrderedEntries(OriginalRecipeDraft);
 {
  for(int32 Slot=0;Slot<6;++Slot){
   const FString Key=FString::Printf(TEXT("FeedSlot%d"),Slot);
   auto Choice=[&](const FString& Suffix){auto* Box=Cast<UComboBoxString>(W->GetWidgetFromName(FName(*(Key+Suffix))));return Box?Box->GetSelectedIndex():INDEX_NONE;};
   const int32 Supplier=Choice(TEXT("Hopper"))-1;if(Supplier<0)continue;
   auto& E=R.Entries.AddDefaulted_GetRef();E.Supplier=Supplier;
   const int32 Role=Choice(TEXT("Role"));E.Enabled=Role<2;E.Additive=(Role%2)==1;
   E.DisplayName=TextOf(W,*(Key+TEXT("Name")));
   if(E.DisplayName.IsEmpty())E.DisplayName=FString::Printf(TEXT("%s %c"),E.Additive?TEXT("첨가제"):TEXT("원료"),'A'+Supplier);
   E.FullStock=Choice(TEXT("Amount"))==1;
   const auto* Previous=PreviousRows.FindByPredicate([Supplier](const auto& V){return V.Supplier==Supplier;});
   auto Kg=[&](const FString& Suffix,double PreviousKg){const FString Field=Key+Suffix;
    return Previous&&TextOf(W,*Field)==ProcessDisplay::Exact(PreviousKg*1000)?PreviousKg:NumberOf(W,*Field)/1000.;};
   E.TargetKg=E.FullStock?0:Kg(TEXT("Target"),Previous?Previous->TargetKg:0);E.ToleranceKg=E.FullStock?0:Kg(TEXT("Tolerance"),Previous?Previous->ToleranceKg:0);
   R.AdditiveEnabled|=E.Enabled&&E.Additive;
  }
  R.Scheduled=R.AdditiveEnabled&&Checked(W,TEXT("RecipeScheduled"));R.DelaySeconds=R.Scheduled?Native(TEXT("RecipeDelay"),OriginalRecipeDraft.DelaySeconds,1.):0;
 }
 R.FeedPressurePa=OriginalRecipeDraft.FeedPressurePa;
 for(int I=0;I<6;++I){
  const double Old=OriginalRecipeDraft.SupplierFeedPa.IsValidIndex(I)?OriginalRecipeDraft.SupplierFeedPa[I]:R.FeedPressurePa.X;
  R.SupplierFeedPa.Add(Native(*FString::Printf(TEXT("RecipeSourcePressure%d"),I),Old,.001));
 }
 R.FeedPressurePa.Y=Native(TEXT("RecipeFeedWeigher"),OriginalRecipeDraft.FeedPressurePa.Y,.001);
 R.FeedPressurePa.Z=Native(TEXT("RecipeFeedReceiver"),OriginalRecipeDraft.FeedPressurePa.Z,.001);
 R.TransferPressurePa.Y=Native(TEXT("RecipeTransferWeigher"),OriginalRecipeDraft.TransferPressurePa.Y,.001);
 R.TransferPressurePa.Z=Native(TEXT("RecipeReceiverPressure"),OriginalRecipeDraft.TransferPressurePa.Z,.001);
 if(OriginalRecipeDraft.SupplierFeedPa.IsEmpty()&&R.FeedPressurePa==OriginalRecipeDraft.FeedPressurePa&&R.TransferPressurePa.Y==OriginalRecipeDraft.TransferPressurePa.Y&&
    !R.SupplierFeedPa.ContainsByPredicate([&](double V){return V!=R.FeedPressurePa.X;}))R.SupplierFeedPa.Reset();
 R.TargetRPM=Native(TEXT("RecipeRPM"),OriginalRecipeDraft.TargetRPM,1.);R.MixingSeconds=Native(TEXT("RecipeMixSeconds"),OriginalRecipeDraft.MixingSeconds,1.);if(DiameterEdited){
  R.TargetCounts.Init(0,6);
  const auto Sizes=Service.IsValid()?Service->LoadedDiametersMm():TArray<double>();
  if(Sizes.Num()!=6){Error=TEXT("모델 호퍼별 장입 지름 확인 대기");return false;}
  if(ProcessRecipe::NeedsDiameterReview(OriginalRecipeDraft,Sizes)&&!Checked(W,TEXT("DiameterReview"))){
   Error=TEXT("환산된 이번 목표 개수와 g를 확인하고 확인란을 선택하세요.");return false;
  }
  R.DiameterMm=Sizes;
  for(int I=0;I<6;++I)if(OriginalRecipeDraft.DiameterMm.IsValidIndex(I)&&
    float(OriginalRecipeDraft.DiameterMm[I]*.0005)==float(Sizes[I]*.0005))
   R.DiameterMm[I]=OriginalRecipeDraft.DiameterMm[I];
  auto SetCount=[&](int I,const FString& Key,double& Kg,double& Tol){
   if(!CountBasedFields.Contains(Key))return true;
   const double N=NumberOf(W,*(Key+TEXT("Count")));
   if(!FMath::IsFinite(N)||N<1||N>1000000||N!=FMath::FloorToDouble(N)){Error=TEXT("목표 개수는 1~1,000,000 사이 정수여야 합니다.");return false;}
   R.TargetCounts[I]=int32(N);
   const bool SameProfile=OriginalRecipeDraft.TargetCounts.IsValidIndex(I)&&OriginalRecipeDraft.TargetCounts[I]==int32(N)&&
    OriginalRecipeDraft.DiameterMm.IsValidIndex(I)&&OriginalRecipeDraft.DiameterMm[I]==R.DiameterMm[I];
   const auto* Entry=PreviousRows.FindByPredicate([I](const auto& E){return E.Supplier==I;});
   if(SameProfile&&Entry){
    Kg=Entry->TargetKg;
   }else Kg=N*ProcessRecipe::GrainKg(R.DiameterMm[I]);
   Tol=0;return true;
  };
  for(int Slot=0;Slot<6;++Slot){
    auto* Box=Cast<UComboBoxString>(W->GetWidgetFromName(FName(*FString::Printf(TEXT("FeedSlot%dHopper"),Slot))));
    const int I=Box?Box->GetSelectedIndex()-1:INDEX_NONE;
    for(auto& E:R.Entries)if(E.Enabled&&!E.FullStock&&E.Supplier==I&&!SetCount(I,FString::Printf(TEXT("FeedSlot%dTarget"),Slot),E.TargetKg,E.ToleranceKg))return false;
  }
 }
 auto Pick=[&](const TCHAR* N){auto* B=Cast<UComboBoxString>(W->GetWidgetFromName(N));return B?B->GetSelectedIndex():INDEX_NONE;};
 const int Kind=Pick(TEXT("FaultKind"));
 if(Kind>0){
  auto& F=R.Exception;F.Kind=Kind==1?TEXT("vt_open"):TEXT("supply_pressure_drop");
  F.Supplier=Pick(TEXT("FaultSource"));
  F.Target=Kind==1?FString(TEXT("VT")):ProcessPlantBinding::SupplierId(Pick(TEXT("FaultTarget")));
  const double N=NumberOf(W,TEXT("FaultArrivals"));
  F.Arrivals=FMath::IsFinite(N)&&N>=1&&N<=MAX_int32&&N==FMath::FloorToDouble(N)?int32(N):0;
  F.DurationSeconds=NumberOf(W,TEXT("FaultDuration"));
  if(Kind==2)F.PressurePa=Native(TEXT("FaultPressure"),OriginalRecipeDraft.Exception.PressurePa,.001);
 }
 Out=R;Error=ProcessRecipe::Validate(R,true);return Error.IsEmpty();
}
void UProcessControlUI::LoadSelectedRecipe()
{
 if(!RecipeEditable()){Refresh();return;}auto* W=Widget.Get();auto* C=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeFileList")));const int I=C?C->GetSelectedIndex()-1:INDEX_NONE;
 FProcessRecipe R;if(!RecipeFiles.IsValidIndex(I))RecipeMessage=TEXT("불러올 레시피를 선택하세요.");
 else if(FProcessRecipeStore().Load(RecipeFiles[I].File,R,RecipeMessage)){FillRecipeDraft(R);if(auto* S=Service.Get();S&&!S->SphereExceptionEnabled())if(auto* Modes=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeExecutionMode"))))Modes->SetSelectedIndex(0);RecipeLoadedPending=true;RecipeMessage=TEXT("불러오기 완료 · 편집값만 변경했습니다. 전체 적용 후 시작하세요.");}
 Refresh();
}
void UProcessControlUI::CopyAppliedRecipe(){if(RecipeEditable())if(auto* S=Service.Get()){FillRecipeDraft(S->GetAppliedRecipe());RecipeMessage=TEXT("현재 적용값을 편집으로 복사했습니다. 장비 명령은 보내지 않았습니다.");}Refresh();}
void UProcessControlUI::ApplyRecipeDraft()
{
 if(RecipeEditable()){FProcessRecipe R;if(ReadRecipeDraft(R,RecipeMessage))if(auto* S=Service.Get())if(S->ApplyRecipe(R,RecipeMessage)){FillRecipeDraft(S->GetAppliedRecipe());RecipeMessage=TEXT("레시피 전체 적용 완료 · 장비 명령 없음. 시작 시 재고·입자 질량을 다시 확인하고 이번 실행값으로 확정합니다.");}}
 Refresh();
}
void UProcessControlUI::SaveNewRecipe()
{
 if(RecipeEditable()){FProcessRecipe R;FString File;if(ReadRecipeDraft(R,RecipeMessage)){R.Name=TextOf(Widget.Get(),TEXT("RecipeName"));if(FProcessRecipeStore().SaveNew(R,File,RecipeMessage)){RefreshRecipeList(File);RecipeMessage=TEXT("새 레시피 저장 완료 · 편집값을 저장했으며 적용값/장비 상태는 바꾸지 않았습니다.");}}}
 Refresh();
}
void UProcessControlUI::OverwriteSelectedRecipe()
{
 if(!RecipeEditable()){Refresh();return;}auto* W=Widget.Get();auto* C=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeFileList")));const int I=C?C->GetSelectedIndex()-1:INDEX_NONE;
 if(!RecipeFiles.IsValidIndex(I)||!Checked(W,TEXT("RecipeOverwriteConfirm")))RecipeMessage=TEXT("목록에서 레시피를 선택하고 덮어쓰기 확인란을 직접 선택하세요.");
 else {FProcessRecipe R;if(ReadRecipeDraft(R,RecipeMessage)){R.Name=TextOf(W,TEXT("RecipeName"));if(FProcessRecipeStore().ReplaceSelected(RecipeFiles[I].File,R,RecipeMessage,RecipeFiles[I].Version)){const FString File=RecipeFiles[I].File;RefreshRecipeList(File);RecipeMessage=TEXT("선택 레시피 덮어쓰기 완료 · 적용값/장비 상태는 유지했습니다.");}}}
 RecipeSelectionChanged(FString(),ESelectInfo::Direct);Refresh();
}
void UProcessControlUI::RefreshRecipeControls()
{
 auto* W=Widget.Get();auto* S=Service.Get();if(!W||!S||!RecipePanel)return;
 if(auto* B=W->GetWidgetFromName(TEXT("RecipeToggle")))B->SetVisibility(!OperatorLayoutBuilt&&Is3D()?ESlateVisibility::Collapsed:ESlateVisibility::Visible);
 RecipePanel->SetVisibility(RecipeOpen&&!Is3D()?ESlateVisibility::Visible:ESlateVisibility::Collapsed);if(!RecipeOpen||Is3D())return;
 const bool Edit=!S->WebOwnsControl()&&!S->AutoRun.State.Active&&!S->State.AutomationActive&&!S->State.IsStopping();
 const auto Applied=S->GetAppliedRecipe();
 if(!RecipeDirty&&!RecipeLoadedPending&&!ProcessRecipe::Same(OriginalRecipeDraft,Applied))FillRecipeDraft(Applied);
 if(auto* Check=Cast<UCheckBox>(W->GetWidgetFromName(TEXT("FaultSpheres40mm")))){
  Check->SetIsChecked(S->SphereExceptionEnabled());
  const FString Why=S->WebOwnsControl()?S->LocalOperatorReason():S->SphereExceptionChangeReason();
  Check->SetIsEnabled(Why.IsEmpty());
  Check->SetToolTipText(FText::FromString(Why));
  Label(W,TEXT("SphereStatus"),Why.IsEmpty()?TEXT("레시피와 별도로 설정합니다. 운전 후 변경은 다음 초기 장입에 적용됩니다."):Why);
 }
 if(auto* Body=W->GetWidgetFromName(TEXT("ExceptionBody"))){
  Body->SetIsEnabled(Edit);
  if(Body->GetVisibility()!=ESlateVisibility::Collapsed){
   auto* Kind=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("FaultKind")));
   const int K=Kind?Kind->GetSelectedIndex():0;
   FProcessRecipe Candidate;FString Why,Field;
   ReadRecipeDraft(Candidate,Why);
   const FString Issue=ProcessRecipe::ExceptionError(Candidate,Field);
   for(const TCHAR* Key:{TEXT("Kind"),TEXT("Source"),TEXT("Target"),TEXT("Arrivals"),TEXT("Duration"),TEXT("Pressure")}){
    const FString Name=FString(TEXT("Fault"))+Key;
    const bool DropOnly=Name==TEXT("FaultTarget")||Name==TEXT("FaultPressure");
    const bool Show=Name==TEXT("FaultKind")||(K>0&&(!DropOnly||K==2));
    W->GetWidgetFromName(*(Name+TEXT("Column")))->SetVisibility(Show?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
    Label(W,*(Name+TEXT("Error")),Field==Key?Issue:FString());
   }
   W->GetWidgetFromName(TEXT("FaultValveTarget"))->SetVisibility(K==1?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
   Label(W,TEXT("FaultPreview"),!Issue.IsEmpty()?Issue:K>0&&Candidate.Exception.Kind.IsEmpty()?Why:K==0&&S->SphereExceptionEnabled()?ProcessRecipe::ForeignChargeDescription(EPlantForeignCharge::Spheres40mmAB):ProcessRecipe::ExceptionPreview(Candidate.Exception));
  }
 }
 const auto Sizes=S->LoadedDiametersMm();
 if(LastRecipeDiametersMm!=Sizes || LastRecipeEpoch!=S->State.Snapshot.Epoch){
  LastRecipeDiametersMm=Sizes;LastRecipeEpoch=S->State.Snapshot.Epoch;
  if(auto* Review=Cast<UCheckBox>(W->GetWidgetFromName(TEXT("DiameterReview"))))Review->SetIsChecked(false);
  SyncGrainTargets();
 }
 const bool ReviewNeeded=ProcessRecipe::NeedsDiameterReview(OriginalRecipeDraft,Sizes);
 FString SizeText;
 for(int32 I=0;I<Sizes.Num();++I)SizeText+=FString::Printf(TEXT("%s%c %s"),I?TEXT(" · "):TEXT(""),'A'+I,*ProcessDisplay::Number(Sizes[I],4));
 Label(W,TEXT("CommonGrainDiameter"),Sizes.IsEmpty()?FString(TEXT("장입 지름 확인 대기")):TEXT("장입 지름 (mm)  ")+SizeText+(ReviewNeeded?TEXT(" · 저장된 지름이 달라 목표를 다시 환산했습니다."):TEXT("")));
 if(auto* Review=W->GetWidgetFromName(TEXT("DiameterReview"))){Review->SetVisibility(ReviewNeeded?ESlateVisibility::Visible:ESlateVisibility::Collapsed);Review->SetIsEnabled(Edit);}
 if(auto* V=W->GetWidgetFromName(TEXT("NewParticleCharge"))){
  V->SetIsEnabled(true);V->SetToolTipText(FText::FromString(TEXT("원료 준비에서 방식과 처음 담을 개수를 정하세요. 목표만 적용하면 장비 상태는 유지됩니다.")));
 }
 for(int I=0;I<6;++I)if(auto* Field=W->GetWidgetFromName(FName(*FString::Printf(TEXT("RecipeSourcePressure%d"),I))))Field->SetIsEnabled(Edit);
 for(const TCHAR* N:{TEXT("RecipeName"),TEXT("RecipeScheduled"),TEXT("RecipeDelay"),TEXT("RecipeRPM"),TEXT("RecipeMixSeconds"),TEXT("RecipeFeedWeigher"),TEXT("RecipeFeedReceiver"),TEXT("RecipeTransferWeigher"),TEXT("RecipeReceiverPressure"),TEXT("RecipeFileList"),TEXT("RecipeLoad"),TEXT("RecipeCopyApplied"),TEXT("RecipeApply"),TEXT("RecipeSaveNew"),TEXT("RecipeOverwrite"),TEXT("RecipeOverwriteConfirm")})if(auto* V=W->GetWidgetFromName(N))V->SetIsEnabled(Edit);
 auto* OtherSources=CastChecked<UVerticalBox>(W->GetWidgetFromName(TEXT("OtherSourcePressures")));
 UVerticalBox* Docks[6]={};
 const double FeedWh=NumberOf(W,TEXT("RecipeFeedWeigher"));
 Label(W,TEXT("RecipeTransferPair"),ProcessOperatingReadout::PressurePair(INDEX_NONE,
     NumberOf(W,TEXT("RecipeTransferWeigher")),NumberOf(W,TEXT("RecipeReceiverPressure")),false));
 bool HasAdditive=false;
 for(int Slot=0;Slot<6;++Slot){
  const FString Key=FString::Printf(TEXT("FeedSlot%d"),Slot);
  auto Choice=[&](const TCHAR* Suffix){return CastChecked<UComboBoxString>(W->GetWidgetFromName(*(Key+Suffix)))->GetSelectedIndex();};
  const int Hopper=Choice(TEXT("Hopper"));
  const bool Assigned=Hopper>0,Target=Assigned&&Choice(TEXT("Amount"))==0;
  const bool UsesSource=Assigned&&Choice(TEXT("Role"))<2;
  const bool CountGoal=CountBasedFields.Contains(Key+TEXT("Target"));
  auto* Goal=CastChecked<UTextBlock>(W->GetWidgetFromName(*(Key+TEXT("GoalSummary"))));
  Goal->SetVisibility(Assigned?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
  if(Assigned){
   const double G=NumberOf(W,*(Key+TEXT("Target"))),Tol=NumberOf(W,*(Key+TEXT("Tolerance")));
   FString Line=TEXT("이 호퍼의 전량 · 배치 시작 시점 재고 기준");
   if(Target&&CountGoal){
    const double N=NumberOf(W,*(Key+TEXT("TargetCount")));
    Line=FMath::IsFinite(N)&&N>=1&&N<=1000000&&N==FMath::FloorToDouble(N)?
        FString::Printf(TEXT("정확히 %d개 · 약 %s"),int32(N),
            Sizes.IsValidIndex(Hopper-1)&&ProcessRecipe::ValidDiameter(Sizes[Hopper-1])?*(ProcessDisplay::Number(N*ProcessRecipe::GrainKg(Sizes[Hopper-1])*1000)+TEXT(" g")):TEXT("미확인")):FString(TEXT("목표 개수 확인 중"));
   }else if(Target){
    Line=FMath::IsFinite(G)&&G>0&&FMath::IsFinite(Tol)&&Tol>=0&&Tol<G?
        FString::Printf(TEXT("목표 %s g · 허용오차 ±%s g · 합격 범위 %s ~ %s g"),*ProcessDisplay::Number(G),
            *ProcessDisplay::Number(Tol),*ProcessDisplay::Number(G-Tol),*ProcessDisplay::Number(G+Tol)):FString(TEXT("목표 질량·허용오차 확인 중"));
   }
   Goal->SetText(FText::FromString(Line));
  }
  auto* Pair=CastChecked<UTextBlock>(W->GetWidgetFromName(*(Key+TEXT("PressurePair"))));
  Pair->SetVisibility(UsesSource?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
  if(UsesSource){
   const int32 I=Hopper-1;
   if(!Docks[I])Docks[I]=CastChecked<UVerticalBox>(W->GetWidgetFromName(*(Key+TEXT("PressureDock"))));
   Pair->SetText(FText::FromString(ProcessOperatingReadout::PressurePair(I,
       NumberOf(W,*FString::Printf(TEXT("RecipeSourcePressure%d"),I)),FeedWh,false)));
  }
  auto* Name=CastChecked<UEditableTextBox>(W->GetWidgetFromName(*(Key+TEXT("Name"))));
  Name->SetHintText(Assigned?FText::FromString(FString::Printf(TEXT("%s %c"),Choice(TEXT("Role"))%2?TEXT("첨가제"):TEXT("원료"),'A'+Hopper-1)):FText::GetEmpty());
  HasAdditive|=Assigned&&Choice(TEXT("Role"))==1;
  W->GetWidgetFromName(*Key)->SetIsEnabled(Edit);
  auto VisibleCell=[](UWidget* Cell,bool Visible){
   if(auto* Wrapper=Cast<USizeBox>(Cell->GetParent()))Cell=Wrapper;
   Cell->SetVisibility(Visible?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
  };
  for(const TCHAR* Suffix:{TEXT("Role"),TEXT("Amount"),TEXT("NameColumn")})
   VisibleCell(W->GetWidgetFromName(*(Key+Suffix)),Assigned);
  for(const TCHAR* Suffix:{TEXT("Target"),TEXT("TargetCount"),TEXT("Tolerance")}){
   auto* Field=W->GetWidgetFromName(*(Key+Suffix));
   auto* Column=W->GetWidgetFromName(*(Key+Suffix+TEXT("Column")));
   VisibleCell(Column,Target&&(!CountGoal||FCString::Strcmp(Suffix,TEXT("Tolerance"))!=0));
   Field->SetIsEnabled(Edit&&Target&&(FCString::Strcmp(Suffix,TEXT("Tolerance"))!=0||!CountBasedFields.Contains(Key+TEXT("Target"))));
  }
 }
 // Keep one editor per physical hopper. Ordinary refreshes leave its parent and caret intact.
 for(int32 I=0;I<6;++I){
  auto* Column=W->GetWidgetFromName(*FString::Printf(TEXT("RecipeSourcePressure%dColumn"),I));
  auto* Destination=Docks[I]?Docks[I]:OtherSources;
  if(Column->GetParent()!=Destination){Column->RemoveFromParent();Destination->AddChildToVerticalBox(Column);}
 }
 OtherSources->SetVisibility(OtherSources->GetChildrenCount()>1?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
 W->GetWidgetFromName(TEXT("RecipeScheduled"))->SetVisibility(HasAdditive?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
 W->GetWidgetFromName(TEXT("RecipeDelay"))->SetIsEnabled(Edit&&HasAdditive&&Checked(W,TEXT("RecipeScheduled")));
 Label(W,TEXT("RecipeOrder"),TEXT("위에서 아래로 계량합니다. 예약 첨가제는 마지막에 한 종류만 지정하세요."));
 const bool Modified=S->RecipeRevision>0&&!ProcessRecipe::Same(Applied,S->RecipeMetadata);
 auto* Files=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeFileList")));
 const int32 Choice=Files?Files->GetSelectedIndex()-1:INDEX_NONE;
 const bool Selected=RecipeFiles.IsValidIndex(Choice);
 for(const TCHAR* Name:{TEXT("RecipeLoad"),TEXT("RecipeOverwriteConfirm"),TEXT("RecipeOverwrite")})
  if(auto* Control=W->GetWidgetFromName(Name))Control->SetIsEnabled(Edit&&Selected);
 FString Draft=RecipeLoadedPending?TEXT("편집 중 · ")+OriginalRecipeDraft.Name+TEXT(" · 미적용"):FString();
 if(RecipeDirty)Draft+=(Draft.IsEmpty()?FString():FString(TEXT(" · ")))+TEXT("변경사항 미적용");
 if(Draft.IsEmpty())Draft=S->RecipeRevision>0?TEXT("편집값과 현재 적용값 일치"):TEXT("현재 운전 설정");
 const FString Selection=Selected?TEXT("선택 파일 · ")+RecipeFiles[Choice].Name:
  FString(TEXT("저장 레시피 미선택"));
 Label(W,TEXT("RecipeNotice"),Selection+TEXT("  |  ")+Draft+((RecipeDirty||RecipeLoadedPending)?TEXT(" · 편집값 미적용 · 레시피 검증·적용"):TEXT(" · 저장 파일 없이 개별 목표를 입력할 수 있습니다.")));
 Label(W,TEXT("RecipeDraftState"),Draft);
 Label(W,TEXT("RecipeAppliedSummary"),TEXT("현재 적용값 · 시작 버튼이 사용할 설정")+(Modified?FString(TEXT(" (변경됨)")):FString())+TEXT("\n")+ProcessRecipe::Summary(Applied));
 Label(W,TEXT("RecipeMessage"),RecipeMessage.IsEmpty()?TEXT("Saved/BatchRecipes · 호퍼별 전량 지원 · 이전 파일 호환 · 예약 N은 목표 RPM 실제 적용 후 수취 출구를 열 시각입니다."):RecipeMessage);
}
