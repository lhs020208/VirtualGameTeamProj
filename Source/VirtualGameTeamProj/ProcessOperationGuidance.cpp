#include "ProcessOperatingReadout.h"
#include "ProcessControlUI.h"
#include "Components/ComboBoxString.h"
#include "ProcessControlService.h"
#include "ProcessDisplay.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Components/Border.h"
#include "HAL/PlatformTime.h"
#include "Components/EditableTextBox.h"
#include "Components/ScrollBox.h"
#include "ProcessNumericField.h"

// Presentation only. CanStart/CanRecover and the existing service own every admission decision.
void UProcessControlUI::OpenStartSetting()
{
 auto* C=Service.Get();auto* W=Widget.Get();if(!C||!W)return;
 if(ParticleSettingsOpen){OpenRecipeSettings();return;}
 FString Key;
 C->RecipeStartReason(ExceptionRunSelected(),FPlatformTime::Seconds(),&Key);
 if((C->State.InStartupStandby()&&!ReviewingStart&&!RecipeDirty&&!RecipeLoadedPending&&C->RecipeRevision==0)||Key==TEXT("charge")){
  NewParticleCharge();return;
 }
 OpenRecipeSettings();
 FString Name;
 if(Key.IsEmpty()&&(RecipeDirty||RecipeLoadedPending))Name=TEXT("RecipeApply");
 else if(Key==TEXT("duration"))Name=TEXT("RecipeMixSeconds");
 else if(Key==TEXT("rpm"))Name=TEXT("RecipeRPM");
 else if(Key.StartsWith(TEXT("target-"))||Key.StartsWith(TEXT("count-"))){
  const int Supplier=Key[Key.Len()-1]-'a';
  for(int I=0;I<6;++I){
   const FString Slot=FString::Printf(TEXT("FeedSlot%d"),I);
   auto* Hopper=Cast<UComboBoxString>(W->GetWidgetFromName(*(Slot+TEXT("Hopper"))));
   if(Hopper&&Hopper->GetSelectedIndex()==Supplier+1){Name=Slot+TEXT("Target");break;}
  }
  if(!Name.IsEmpty()&&Key.StartsWith(TEXT("count-")))Name+=TEXT("Count");
 }
 if(auto* Field=Name.IsEmpty()?nullptr:W->GetWidgetFromName(*Name)){
  if(auto* Scroll=Cast<UScrollBox>(W->GetWidgetFromName(TEXT("RecipeScroll"))))
   Scroll->ScrollWidgetIntoView(Field,false,EDescendantScrollDestination::Center);
  Field->SetKeyboardFocus();
 }
}
void UProcessControlUI::OpenRecipeSettings()
{
 EnterSettingsView();
 ParticleSettingsOpen=false;
 OperatorDetailsOpen=false;
 RecipeOpen=true;
 if(auto* W=Widget.Get())if(auto* Scroll=Cast<UScrollBox>(W->GetWidgetFromName(TEXT("RecipeScroll"))))Scroll->SetScrollOffset(0);
 RefreshRecipeList();
 Refresh();
}
void UProcessControlUI::RememberRecoveryCheck()
{
 auto* C=Service.Get();if(!C)return;
 if(!C->AutoRun.CanRecover(C->State,FPlatformTime::Seconds()).IsEmpty()){CheckedRun.Invalidate();return;}
 const auto& M=C->State;CheckedRun=C->AutoRun.State.RunId;CheckedStop=M.StopRequest;CheckedCommand=M.LastRequest;
 CheckedEpoch=M.Snapshot.Epoch;CheckedConnection=M.Connection;CheckedControl=M.Snapshot.RequestedControlRevision;CheckedSimulationSeconds=M.Snapshot.PhysicalSeconds;
}
bool UProcessControlUI::RecoveryCheckCurrent() const
{
 const auto* C=Service.Get();if(!C)return false;const auto& M=C->State;
 return CheckedRun.IsValid()&&CheckedRun==C->AutoRun.State.RunId&&CheckedStop==M.StopRequest&&CheckedCommand==M.LastRequest&&
  CheckedEpoch==M.Snapshot.Epoch&&CheckedConnection==M.Connection&&CheckedControl==M.Snapshot.RequestedControlRevision&&CheckedSimulationSeconds==M.Snapshot.PhysicalSeconds&&
  C->AutoRun.CanRecover(M,FPlatformTime::Seconds()).IsEmpty();
}
void UProcessControlUI::RefreshOperationGuidance()
{
 auto* W=Widget.Get();auto* C=Service.Get();if(!W||!C)return;const auto& M=C->State;const auto& S=M.Snapshot;const auto& A=C->AutoRun.State;
 const double Now=FPlatformTime::Seconds();const bool Fresh=M.Connected&&S.Validity==EPlantValueValidity::Valid&&S.PublishedWallSeconds>0&&Now>=S.PublishedWallSeconds&&Now-S.PublishedWallSeconds<=2.;
 const bool Same=A.Epoch==S.Epoch&&A.Connection==M.Connection,Recovery=Same&&A.RecoveryPending&&!A.Active;
 FString StartKey;
 const FString StartWhy=C->RecipeStartReason(ExceptionRunSelected(),Now,&StartKey),RecoverWhy=C->AutoRun.CanRecover(M,Now);
 const auto* Foreign=Fresh&&Recovery?C->OperatorWarnings().FindByPredicate([](const auto& V){return V.Key.StartsWith(TEXT("foreign/"));}):nullptr;
 const bool Checked=Recovery&&RecoveryCheckCurrent(),Ready=Recovery&&RecoverWhy.IsEmpty();
 auto Put=[&](const TCHAR* N,const FString& V){if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(N)))T->SetText(FText::FromString(V));};
 auto Show=[&](const TCHAR* N,bool V){if(auto* X=W->GetWidgetFromName(N))X->SetVisibility(V?ESlateVisibility::Visible:ESlateVisibility::Collapsed);};
 auto Caption=[&](const TCHAR* N,const TCHAR* V){if(auto* B=Cast<UButton>(W->GetWidgetFromName(N)))if(auto* T=Cast<UTextBlock>(B->GetContent()))T->SetText(FText::FromString(V));};
 const bool Standby=Fresh&&M.InStartupStandby();
 const bool Setup=Standby&&!A.Active&&!Recovery&&M.StopStage==EProcessStopStage::None&&S.Error.IsEmpty()&&C->OperatorWarnings().IsEmpty();
 const bool Dirty=RecipeDirty||RecipeLoadedPending;
 const bool First=Setup&&!ReviewingStart&&!RecipeOpen&&!ParticleSettingsOpen&&!Dirty&&C->RecipeRevision==0;
 if(Setup)Show(TEXT("ManualResume"),false);
 Show(TEXT("StartupManual"),Setup&&!Is3D()&&!RecipeOpen&&!ParticleSettingsOpen);
 if(auto* Button=Cast<UButton>(W->GetWidgetFromName(TEXT("StartupManual")))){
  const FString Why=C->WebOwnsControl()?C->LocalOperatorReason():M.UnavailableReason(TEXT("plant"),EProcessCommand::Resume,1,Now);
  Button->SetIsEnabled(Why.IsEmpty());Button->SetToolTipText(FText::FromString(Why));
 }
 Caption(TEXT("ManualResume"),Standby?TEXT("수동 운전 시작"):TEXT("계산만 재개"));
 Put(TEXT("CalculationResumeHelp"),Standby?TEXT("레시피 없이 계산을 시작합니다. 밸브·압력·혼합기는 별도로 조작하세요."):TEXT("계산을 다시 시작합니다. 중단된 자동 투입은 대기합니다."));
 Caption(TEXT("ResumeBatch"),TEXT("남은 양\n이어서 투입"));Caption(TEXT("CheckBatch"),TEXT("배치 상태 확인"));
 Show(TEXT("AutoStartAContainer"),!Is3D()&&!Recovery);Show(TEXT("ResumeBatchContainer"),!Is3D()&&Recovery);
 Show(TEXT("OperatorOpenRecipe"),!Is3D()&&!Recovery&&!A.Active&&!RecipeOpen&&!M.IsStopping()&&M.StopStage!=EProcessStopStage::Failed&&(First||Dirty||!StartKey.IsEmpty())&&!ParticleSettingsOpen);
 Show(TEXT("CheckBatch"),!Is3D()&&Recovery);
 if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("CheckBatch"))))B->SetIsEnabled(Recovery&&!M.IsStopping());
 FString Action=Dirty?TEXT("레시피 검증·적용으로 이동"):TEXT("② 이번 배치 목표 설정");
 if(First)Action=TEXT("① 초기 장입 확인");
 else if(StartKey==TEXT("duration"))Action=TEXT("혼합 시간 입력으로 이동");
 else if(StartKey==TEXT("rpm"))Action=TEXT("혼합 RPM 입력으로 이동");
 else if(StartKey==TEXT("charge"))Action=TEXT("초기 장입 설정 열기");
 else if(StartKey.Contains(TEXT("-")))Action=FString::Printf(TEXT("공급 %c 목표 입력으로 이동"),FChar::ToUpper(StartKey[StartKey.Len()-1]));
 Caption(TEXT("OperatorOpenRecipe"),*Action);
 const auto R=C->GetAppliedRecipe();
 TArray<FString> Goals;
 auto AddGoal=[&](int I,double Kg,double Tol){
  const int Count=R.TargetCounts.IsValidIndex(I)?R.TargetCounts[I]:0;
  const FString Amount=Count>0?FString::Printf(TEXT("%d개"),Count):Kg>0?
   ProcessDisplay::Mass(Kg)+TEXT(" ± ")+ProcessDisplay::Mass(Tol):FString(TEXT("목표 미설정"));
  Goals.Add(FString::Printf(TEXT("%c %s"),'A'+I,*Amount));
 };
 for(const auto& E:ProcessRecipe::OrderedEntries(R))if(E.Enabled){
  if(E.FullStock)Goals.Add(FString::Printf(TEXT("%c 전량"),'A'+E.Supplier));
  else AddGoal(E.Supplier,E.TargetKg,E.ToleranceKg);
 }
 const FString AppliedTitle=C->RecipeRevision>0?(R.Name.IsEmpty()?FString(TEXT("현재 적용")):TEXT("현재 적용 · ")+R.Name):FString(TEXT("현재 운전 설정"));
 FString StartValues=FString::Join(Goals,TEXT(" → "))+TEXT(" · ")+ProcessDisplay::Number(R.TargetRPM)+TEXT(" RPM · 혼합 ")+ProcessDisplay::Number(R.MixingSeconds)+TEXT(" 해석초");
 if(R.AdditiveEnabled)StartValues+=R.Scheduled?TEXT(" · 첨가제 예약 ")+ProcessDisplay::Number(R.DelaySeconds)+TEXT("초"):FString(TEXT(" · 첨가제 초기 투입"));
 const bool ExceptionMode=ExceptionRunSelected();
 if(ExceptionMode){
  if(C->SphereExceptionEnabled())StartValues+=TEXT(" · ")+ProcessRecipe::ForeignChargeDescription(EPlantForeignCharge::Spheres40mmAB);
  if(!R.Exception.Kind.IsEmpty()||!C->SphereExceptionEnabled())StartValues+=TEXT(" · ")+ProcessRecipe::ExceptionPreview(R.Exception);
 }
 Caption(TEXT("AutoStartA"),ExceptionMode?TEXT("예외 상황 실행"):TEXT("자동 배치 시작"));
 Put(TEXT("OperatorAppliedRecipe"),AppliedTitle+TEXT(" · ")+StartValues);
 FString Hint;
 if(Recovery){
  FString Title,Why;
  if(M.StopStage==EProcessStopStage::Failed){Title=TEXT("전체 정지 실패 · 재시도 필요");Why=M.StopDescription()+TEXT(" · ")+M.StopFailureEquipment;if(const auto* Stop=M.History.Find(M.StopRequest))Why+=TEXT(" · ")+Stop->Message;Hint=TEXT("정지 실패 · ")+M.StopFailureEquipment+TEXT("\n전체 정지를 다시 요청하고 적용 결과를 확인하세요.");}
  else if(M.IsStopping()){Title=TEXT("정지 요청됨 · 전체 정지 확인 중");Why=TEXT("미확인: ")+M.UnconfirmedEquipment();Hint=TEXT("장비 정지 적용을 기다리세요.\n공기·압력·밸브·RPM·계산 정지 확인 중");}
  else if(!S.Recovery.ForeignIds.IsEmpty()){
   Title=TEXT("배치 재개 차단 · 오원료 유입");Why=Foreign?Foreign->Observation:RecoverWhy;Hint=Why+TEXT("\n배치 중단 후 초기화 절차로 진행하세요.");
  }
  else if(Ready){
   Title=Checked?TEXT("배치 상태 확인 완료 · 재개 가능"):TEXT("전체 정지 확인 완료 · 수동 조치 / 배치 상태 확인");
   Why=Checked?TEXT("확인된 배치 기록을 보존합니다. ‘남은 양 이어서 투입’을 명시적으로 누르세요."):TEXT("필요한 수동 조치 후 전체 정지를 다시 확인하고 ‘배치 상태 확인’을 누르세요. 계산만 재개해도 자동 투입은 시작되지 않습니다.");
   Hint=Checked?TEXT("재개 가능 · 확인된 양은 보존됩니다.\n남은 양 이어서 투입을 누르세요."):TEXT("전체 정지 확인 완료 · 배치 기록 보존\n배치 상태 확인으로 원료별 남은 양을 확인하세요.");
  }else{
   const bool Manual=Fresh&&!M.IsStopping()&&M.StopStage!=EProcessStopStage::Failed&&(S.RequestedRunning||S.Execution!=EPlantExecutionState::Paused);
   Title=Manual?TEXT("수동 조치 중 · 자동 배치 정지 유지"):TEXT("배치 재개 보류 · 상태 확인 필요");Why=RecoverWhy;
   Hint=RecoverWhy+TEXT("\n")+(Manual?TEXT("수동 조치 후 전체 정지 → 배치 상태 확인"):TEXT("사유를 해결한 뒤 배치 상태 확인을 다시 누르세요."));
  }
  // Preserve confirmed contamination/stop failures together with stale-data status.
  if(!Fresh){Why+=TEXT(" · 현재값 미확인: 최신 작업자 데이터 대기");if(!S.Error.IsEmpty())Why+=TEXT(" · ")+S.Error;}
  Put(TEXT("OperatorStage"),Title);Put(TEXT("OperatorReason"),Why);
  if(auto* Panel=Cast<UBorder>(W->GetWidgetFromName(TEXT("OperatorStatePanel"))))Panel->SetBrushColor(M.StopStage==EProcessStopStage::Failed||!S.Recovery.ForeignIds.IsEmpty()?FLinearColor(1,.86f,.85f):FLinearColor(.86f,.93f,.98f));
  FString Totals=TEXT("보존된 배치 · 원료별 상태\n");
  const bool Proven=Checked&&S.Recovery.Valid&&S.ModelParticleMassKg>0;
  for(int I=0;I<6;++I){if(!A.UsesSupplier(I))continue;
   const auto* Material=S.Recovery.Materials.FindByPredicate([&](const FPlantRecoveryMaterial& V){return V.Supplier==I;});
   Totals+=FString::Printf(TEXT("%c  "),TCHAR('A'+I));
   if(!Proven||!Material||Material->Unknown){Totals+=TEXT("확인 중 · 배치 상태 확인 필요\n");continue;}
   const auto& V=*Material;const double Unit=S.SourceKg(V.Supplier);const bool Final=!V.SelectedIds.IsEmpty();
   const double Passed=(V.SupplyConnector+V.Weighing+V.Pipe+V.Receiver+V.MixerConnector+V.Mixer)*Unit;
   const double Target=A.DoseFor(I,false);
   const double Remaining=Final?FMath::Max(0,V.SelectedIds.Num()-V.Mixer)*Unit:A.UsesFullStock(I)?V.Source*Unit:FMath::Max(0.,Target-Passed);
   Totals+=TEXT("이미 공급 ")+ProcessDisplay::Mass(Passed)+TEXT("\n수취 ")+ProcessDisplay::Mass(V.Receiver*Unit)+TEXT(" · 혼합기 ")+ProcessDisplay::Mass(V.Mixer*Unit);
   Totals+=TEXT("\n이동 중 ")+ProcessDisplay::Mass((V.SupplyConnector+V.Pipe+V.MixerConnector)*Unit)+TEXT(" · 남은 ")+(Final?TEXT("혼합기 이송 "):TEXT("공급 "))+ProcessDisplay::Mass(Remaining)+TEXT("\n");
   if(Final&&(V.Weighing+V.Pipe+V.SupplyConnector)>0)Totals+=TEXT("수취까지 남은 양 ")+ProcessDisplay::Mass((V.Weighing+V.Pipe+V.SupplyConnector)*Unit)+TEXT("\n");
  }
  if(A.MixerAppliedSimulationSeconds>=0&&A.MixingElapsedSeconds<A.MixingDurationSeconds)
   Totals+=FString::Printf(TEXT("%g RPM으로 남은 혼합 %.2g초 재개\n"),A.TargetMixerRPM,FMath::Max(0.,A.MixingDurationSeconds-A.MixingElapsedSeconds));
  if(Checked)Totals+=TEXT("이어갈 단계: ")+FProcessAutoRun::StageText(A.RecoveryNext)+TEXT("\n");
  Totals+=TEXT("시뮬레이션 계산값 · 모델 기준\n계산 적용 RPM ")+(Fresh&&S.AppliedRPMValid?ProcessDisplay::Number(S.AppliedRPM):FString(TEXT("미확인")));
  Put(TEXT("OperatorSummary"),Totals);
 }else if(A.Active){Hint=TEXT("자동 실행 중 · 현재 단계와 대기 이유는 위에 표시됩니다.\n전체 정지는 언제든 요청할 수 있습니다.");}
 else if(Fresh&&Same&&A.Stage==EProcessAutoStage::Complete){Hint=TEXT("배치 완료 · 확정 결과 보존\n")+(StartWhy.IsEmpty()?FString(TEXT("새 배치 시작 가능 · 적용값을 확인한 뒤 시작하세요.")):TEXT("새 배치 시작 불가: ")+StartWhy);}
 else{
  const auto* FileList=Cast<UComboBoxString>(W->GetWidgetFromName(TEXT("RecipeFileList")));
  const FString RecipeState=C->RecipeRevision>0?TEXT("레시피 적용됨"):FileList&&FileList->GetSelectedIndex()>0?TEXT("현재 운전 설정"):TEXT("저장 레시피 미선택");
  Hint=StartWhy.IsEmpty()?RecipeState+TEXT(" · 시작 가능\n자동 배치 시작을 눌러 실행하세요."):RecipeState+TEXT("\n자동 시작 불가: ")+StartWhy;
  if(Setup){
   if(First)Hint=TEXT("자동 배치는 ① 초기 장입 확인부터 시작하세요. 수동 운전은 레시피 없이 시작할 수 있습니다.");
   else if(ParticleSettingsOpen)Hint=TEXT("현재 장입을 그대로 사용하려면 ② 이번 배치 목표 설정을 누르세요.");
   else if(RecipeOpen)Hint=Dirty?TEXT("편집값 미적용 · 레시피 검증·적용 후 ③ 시작 전 확인으로 이동하세요."):TEXT("저장 파일 없이 개별 목표를 입력할 수 있습니다. 설정 후 레시피를 검증·적용하세요.");
   else if(Dirty)Hint=TEXT("편집값 미적용 · 새 값을 사용하려면 레시피를 검증·적용하세요. ")+StartWhy;
   else if(C->WebOwnsControl()&&StartWhy.IsEmpty())Hint=TEXT("시작 가능 · 웹에서 현재 적용값으로 자동 배치를 시작할 수 있습니다.");
  }
  if(!A.RunId.IsValid()||!Same){
   FString Stage=StartWhy.IsEmpty()?TEXT("시작 가능"):TEXT("자동 시작 조건 확인 필요");
   if(S.Execution==EPlantExecutionState::Initializing)Stage=TEXT("설비 준비 중");
   else if(Standby)Stage=TEXT("설정 대기 · 운전 시작 전");
   else if(Fresh&&M.ManualGranted&&S.Execution==EPlantExecutionState::Running)Stage=TEXT("수동 운전 중");
   Put(TEXT("OperatorStage"),Stage);Put(TEXT("OperatorReason"),Hint);
  }
 }
 // Stop confirmation has precedence even when no recoverable batch exists or a batch already completed.
 if(!Recovery&&M.StopStage==EProcessStopStage::Failed){
  FString Why=M.StopDescription()+TEXT(" · ")+M.StopFailureEquipment;if(const auto* Stop=M.History.Find(M.StopRequest))Why+=TEXT(" · ")+Stop->Message;
  Put(TEXT("OperatorStage"),TEXT("전체 정지 실패 · 재시도 필요"));Put(TEXT("OperatorReason"),Why);Hint=Why+TEXT("\n전체 정지를 다시 요청하고 적용 결과를 확인하세요.");
 }else if(!Recovery&&M.IsStopping()){
  Put(TEXT("OperatorStage"),TEXT("정지 요청됨 · 전체 정지 확인 중"));Put(TEXT("OperatorReason"),TEXT("미확인: ")+M.UnconfirmedEquipment());Hint=TEXT("전체 정지 적용 확인 중 · ")+M.UnconfirmedEquipment();
 }else if(!Recovery&&!A.Active&&Same&&A.RecoveryAbandoned){
  Put(TEXT("OperatorStage"),TEXT("배치 중단 · 이력 보존"));Put(TEXT("OperatorReason"),A.RecoveryReason);Hint=TEXT("중단된 배치는 재개하지 않습니다.\n초기화 후 새 배치의 시작 조건을 확인하세요.");
 }
 if(M.IsStopping()||M.StopStage==EProcessStopStage::Failed){
  Put(TEXT("OperatorReason"),ProcessOperatingReadout::Stop(M,Now));
 }else if(Fresh&&!A.Active&&M.StopStage==EProcessStopStage::Complete&&S.Execution==EPlantExecutionState::Paused){
  if(auto* Reason=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("OperatorReason")))){
   const FString Previous=Reason->GetText().ToString(),Stop=ProcessOperatingReadout::Stop(M,Now);
   if(!Previous.Contains(Stop))Put(TEXT("OperatorReason"),Stop+TEXT("\n")+Previous);
  }
 }
 if(Recovery){
  const bool CanResume=Checked&&!C->WebOwnsControl()&&!Is3D();
  if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ResumeBatch"))))B->SetIsEnabled(CanResume);
  if(!M.IsStopping()&&M.StopStage!=EProcessStopStage::Failed)Hint=ProcessOperatingReadout::RecoveryGuidance(C->AutoRun,M,Now,Checked,RecoverWhy);
  if(Foreign)Hint=Foreign->Observation+TEXT(" · ")+C->WarningNextAction(*Foreign);
  if(C->WebOwnsControl())Hint+=TEXT(" · ")+C->LocalOperatorReason();
 }
 if(!Fresh&&M.StopStage!=EProcessStopStage::None){
  Put(TEXT("OperatorStage"),TEXT("정지 상태 미확인"));
  FString Offline=ProcessOperatingReadout::Stop(M,Now);
  if(Recovery&&!S.Recovery.ForeignIds.IsEmpty())Offline+=TEXT(" · ")+RecoverWhy;
  Put(TEXT("OperatorReason"),Offline);
 }
 if(IsObservingScene())Hint=TEXT("3D 관찰 중 · 조작은 2D 운전 화면에서 진행하세요.\n전체 정지는 계속 사용할 수 있습니다.");
 if(!S.Error.IsEmpty()){
  if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("OperatorReason"))))if(!T->GetText().ToString().Contains(S.Error))T->SetText(FText::FromString(T->GetText().ToString()+TEXT(" · 작업자 오류: ")+S.Error));
  Hint+=TEXT("\n작업자 오류: ")+S.Error;
 }
 if(!First&&!ParticleSettingsOpen&&!A.Active&&!Recovery&&!M.IsStopping()&&S.Error.IsEmpty()&&M.StopStage!=EProcessStopStage::Failed)Hint=AppliedTitle+TEXT(" · ")+StartValues+TEXT("\n")+Hint;
 if(ExceptionMode&&Fresh&&C->OperatorWarnings().IsEmpty()&&!A.Active&&!Recovery&&!M.IsStopping()&&M.StopStage!=EProcessStopStage::Failed&&S.Error.IsEmpty()&&!Is3D()){
  Hint=StartWhy;
  if(Hint.IsEmpty())Hint=ExceptionStartFeedback.IsEmpty()?FString(TEXT("예외 상황 실행 가능 · 적용된 조건을 확인한 뒤 시작하세요.")):ExceptionStartFeedback;
  Put(TEXT("OperatorReason"),AppliedTitle+TEXT(" · ")+StartValues+(Dirty?TEXT(" · 편집값 미적용"):TEXT("")));
 }
 if(!A.Active&&!Recovery&&!M.IsStopping()&&!Is3D()&&StartWhy.IsEmpty()&&!ExceptionStartFeedback.IsEmpty())Hint=ExceptionStartFeedback;
 Put(TEXT("OperatorActionHint"),ProcessDisplay::CompactText(Hint));
}
