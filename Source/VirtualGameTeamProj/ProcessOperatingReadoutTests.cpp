#if WITH_DEV_AUTOMATION_TESTS
#include "ProcessOperatingReadout.h"
#include "ProcessControlService.h"
#include "ProcessControlUI.h"
#include "ProcessUIStateAdapter.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/ScopeExit.h"
#include "ProcessPlantBinding.h"
#include "ProcessWebCommands.h"
#include "ProcessWebSnapshot.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOperatingReadoutParity,"ProcessUI.OperatingReadout.SharedSnapshot",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOperatingReadoutParity::RunTest(const FString&)
{
 auto* Service=NewObject<UProcessControlService>();auto& M=Service->State;auto& S=M.Snapshot;auto& Run=Service->AutoRun;auto& A=Run.State;
 M.Connected=true;M.Connection=3;S.Epoch=1;S.Validity=EPlantValueValidity::Valid;S.Execution=EPlantExecutionState::Running;
 S.SourceActorPath=ProcessPlantBinding::SourcePath(ProcessPlantBinding::LowPolyMap);S.RequestedSuppliers.Init(false,6);S.ValveActuators.SetNum(8);
 S.ModelParticleMassKg=.0000402123917;S.AppliedPressureValid=S.AppliedRPMValid=true;
 S.WeighingMass.Validity=S.ReceiverMass.Validity=EPlantValueValidity::Valid;S.ReceiverMass.Kg=.012;
 A.RunId=FGuid::NewGuid();A.Connection=3;A.Epoch=1;A.Active=true;A.ActiveSupplier=S.SequentialBatch.ActiveSupplier=3;
 A.BatchMode=EProcessBatchMode::HopperSequence;FProcessFeedEntry D;D.Supplier=3;D.DisplayName=TEXT("D");D.TargetKg=100*S.SourceKg(3);D.ToleranceKg=0;A.Entries.Add(D);
 auto& B=S.SupplyABatch;B.Supported=B.Valid=true;A.BatchRevision=B.CaptureRevision=10;B.InitialCount=B.TotalCount=110;
 B.InitialKg=B.TotalKg=110*S.SourceKg(3);B.SupplyCloseRequestedRevision=12;B.WeighingCount=90;B.ConnectorCount=6;
 auto& P=S.SupplyDPurge;P.Valid=P.Supported=true;P.ResidualCount=6;
 UWorld::InitializationValues Init;
 Init.AllowAudioPlayback(false).CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Init);
 if(!TestNotNull(TEXT("CPU widget world"),World))return false;
 GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
 ON_SCOPE_EXIT{World->DestroyWorld(false);GEngine->DestroyWorldContext(World);};
 World->InitializeActorsForPlay(FURL());
 auto* Player=NewObject<ULocalPlayer>(GEngine);auto* Controller=World->SpawnActor<APlayerController>();Controller->SetPlayer(Player);
 auto* Class=LoadClass<UUserWidget>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/UI/WBP_ProcessUIV2.WBP_ProcessUIV2_C"));
 auto* Widget=Class?CreateWidget<UUserWidget>(Controller,Class):nullptr;
 if(!TestNotNull(TEXT("level's operator widget"),Widget))return false;
 auto* Adapter=NewObject<UProcessUIStateAdapter>(World);auto* UI=NewObject<UProcessControlUI>(World);
 if(!Adapter->Attach(Widget,nullptr)||!UI->Attach(Widget,Service)){AddError(TEXT("UMG binding failed"));return false;}
 Adapter->CommandUI=UI;
 ON_SCOPE_EXIT{UI->Detach();Adapter->Detach();};
 auto* ExecutionMode=Cast<UComboBoxString>(Widget->GetWidgetFromName(TEXT("RecipeExecutionMode")));
 if(!TestNotNull(TEXT("operator can select recipe execution mode"),ExecutionMode))return false;
 TestEqual(TEXT("normal and exception modes available"),ExecutionMode->GetOptionCount(),2);
 TestEqual(TEXT("normal execution selected at startup"),ExecutionMode->GetSelectedIndex(),0);
 auto Label=[&](const TCHAR* Id){return CastChecked<UTextBlock>(Widget->GetWidgetFromName(Id))->GetText().ToString();};
 ProcessWebCommands::FBridge Bridge;
 FString Dir;FParse::Value(FCommandLine::Get(),TEXT("OperatingReadoutExport="),Dir);
 if(!Dir.IsEmpty())IFileManager::Get().MakeDirectory(*Dir,true);
 auto Frame=[&](const TCHAR* Name,const TCHAR* Stop,double Age=0.){
  const double Now=FPlatformTime::Seconds();S.PublishedWallSeconds=Now-Age;++S.Sequence;
  S.WeighingMass.Kg=B.WeighingCount*S.SourceKg(3);P.ResidualKg=P.ResidualCount*S.SourceKg(3);
  ProcessWebSnapshot::FContext C;C.RunId=TEXT("cpu-run");C.PublisherId=TEXT("cpu-operator");C.PublicationSequence=S.Sequence;C.ActualActorPath=S.SourceActorPath;
  C.Control=Bridge.Describe(Service,true,Now);C.StopStage=Stop;C.StopReason=ProcessOperatingReadout::Stop(M,Now);
  const auto Payload=ProcessWebSnapshot::Serialize(C,&S,&A,Now);
  TSharedPtr<FJsonObject> Env;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload),Env);
  const auto Batch=Env->GetObjectField(TEXT("snapshot"))->GetObjectField(TEXT("batch"));
  const FString Scenario(Name);
  if(Scenario==TEXT("resume")||Scenario==TEXT("observer"))UI->RememberRecoveryCheck();
  UI->Refresh();
  const FString Reason=Label(TEXT("OperatorReason"));
  if(Age==0.&&A.Active){
   TestTrue(Scenario+TEXT(" actual operator banner matches wire dose"),Reason.Contains(Batch->GetStringField(TEXT("dose_status"))));
   TestTrue(Scenario+TEXT(" detail matches wire"),Label(TEXT("OperatorExactValues")).Contains(Batch->GetStringField(TEXT("dose_detail"))));
   for(const TCHAR* Card:{TEXT("Equipment6Text"),TEXT("Equipment7Text")}){
    const FString Caption=Label(Card);
    TestTrue(Scenario+TEXT(" hopper card retains mass and outlet"),Caption.Contains(TEXT(" g"))&&Caption.Contains(TEXT("출구 닫힘")));
   }
  }
  if(Scenario==TEXT("stopping")||Scenario==TEXT("trip"))
   TestTrue(Scenario+TEXT(" native stop matches web"),Reason.Contains(C.StopReason));
  const auto NativeResume=CastChecked<UButton>(Widget->GetWidgetFromName(TEXT("ResumeBatch")));
  if(Scenario==TEXT("resume")){
   TestTrue(TEXT("checked native resume enabled"),NativeResume->GetIsEnabled());
   TestTrue(TEXT("native button shows exact web movement"),Label(TEXT("OperatorActionHint")).Contains(Bridge.Batch.Describe(*Service,Now)->GetObjectField(TEXT("recovery"))->GetStringField(TEXT("movement_summary"))));
  }
  if(Scenario==TEXT("foreign"))TestTrue(TEXT("native blocks with same source and location"),!NativeResume->GetIsEnabled()&&Label(TEXT("OperatorActionHint")).Contains(TEXT("WH-101")));
  if(Age>0)TestTrue(TEXT("native stale state hides stop completion"),!Reason.Contains(TEXT("정지 완료"))&&Reason.Contains(TEXT("미확인")));
  if(!Dir.IsEmpty())TestTrue(TEXT("exported same worker frame"),FFileHelper::SaveStringToFile(Payload,*(Dir/(FString(Name)+TEXT(".json"))),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
  return Batch;
 };
 auto& V=S.ValveActuators[3];V.Closed=false;V.AngleDegrees=2;V.AngularSpeedDegrees=-1;A.Stage=EProcessAutoStage::CloseA;
 TestTrue(TEXT("2 degrees is closing"),Frame(TEXT("closing"),TEXT("none"))->GetStringField(TEXT("dose_status")).Contains(TEXT("D 밸브 닫는 중 · 2°")));
 V.Closed=true;V.AngleDegrees=V.AngularSpeedDegrees=0;B.SupplyClosedRevision=13;B.ClosingExtraKg=4*S.SourceKg(3);A.Stage=EProcessAutoStage::Clearing;
 B.ConnectorCount=P.ResidualCount=1;B.WeighingCount=99;
 TestTrue(TEXT("one residual held"),Frame(TEXT("residual"),TEXT("none"))->GetStringField(TEXT("dose_status")).Contains(TEXT("연결부 1개 남음")));
 B.ConnectorCount=P.ResidualCount=0;B.WeighingCount=100;A.Stage=EProcessAutoStage::WeighingStable;
 TestTrue(TEXT("100 arrived but awaiting stability"),Frame(TEXT("stable"),TEXT("none"))->GetStringField(TEXT("dose_status")).Contains(TEXT("칭량 안정 대기")));
 B.DoseFinalized=true;B.TotalCount=100;B.DoseFinalKg=D.TargetKg;A.Stage=EProcessAutoStage::TransferPressure;
 TestEqual(TEXT("worker confirmation"),Frame(TEXT("final"),TEXT("none"))->GetStringField(TEXT("dose_status")),FString(TEXT("WH-101 계량 확정 · 100개 / 4.021 g")));
 A.Active=false;A.RecoveryPending=true;M.StopStage=EProcessStopStage::Closing;A.Stage=EProcessAutoStage::Cancelled;
 S.MixerDrive.Supported=true;S.AppliedRPM=2.1;V.Closed=false;V.AngleDegrees=12;V.AngularSpeedDegrees=-1;
 const auto Slow=Frame(TEXT("stopping"),TEXT("closing"))->GetStringField(TEXT("stop_reason"));
 TestTrue(TEXT("actual incomplete devices"),Slow.Contains(TEXT("7/8"))&&Slow.Contains(TEXT("12°"))&&Slow.Contains(TEXT("실제 2.1 RPM")));
 V=FPlantValveActuatorSnapshot();S.AppliedRPM=0;M.StopStage=EProcessStopStage::Complete;M.ManualGranted=true;S.Execution=EPlantExecutionState::Paused;
 S.MixerDrive.Tripped=true;TestTrue(TEXT("overload at zero"),Frame(TEXT("trip"),TEXT("complete"))->GetStringField(TEXT("stop_reason")).Contains(TEXT("과부하 정지")));S.MixerDrive.Tripped=false;
 B.DoseFinalized=false;B.DoseFinalKg=0;B.WeighingCount=88;B.ConnectorCount=P.ResidualCount=12;B.SourceCount=B.InventorySourceCount=10;B.TotalCount=110;
 auto& R=S.Recovery;R.Supported=R.Valid=true;R.Materials.SetNum(6);for(int I=0;I<6;++I)R.Materials[I].Supplier=I;
 R.Materials[3].SupplyConnector=12;R.Materials[3].Weighing=88;R.Materials[3].Source=10;A.TargetMassKg=D.TargetKg;
 B.WeighingCount=R.Materials[3].Weighing=1;B.ConnectorCount=P.ResidualCount=R.Materials[3].SupplyConnector=2;
 B.SourceCount=B.InventorySourceCount=R.Materials[3].Source=0;B.TotalCount=3;
 A.TargetMassKg=A.Entries[0].TargetKg=3*S.SourceKg(3);
 auto Review=[&](){return Bridge.Batch.Describe(*Service,FPlatformTime::Seconds())->GetObjectField(TEXT("recovery"));};
 TestFalse(TEXT("admissible but not yet reviewed"),Review()->GetBoolField(TEXT("plan_confirmed")));
 TestTrue(TEXT("operator reviews the service snapshot"),Service->RecordRecoveryReview(FPlatformTime::Seconds()).IsEmpty());
 TestTrue(TEXT("observer can read reviewed movement without a web check"),Review()->GetBoolField(TEXT("plan_confirmed")));
 TestFalse(TEXT("view does not authorize web resume"),Review()->GetBoolField(TEXT("checked")));
 TestEqual(TEXT("view yields no execution token"),Review()->GetStringField(TEXT("check_token")),FString());
 TestEqual(TEXT("read-only movement excludes WH arrivals"),Review()->GetStringField(TEXT("movement_summary")),FString(TEXT("원료 D · D 연결부 → WH-101 · 남은 2개")));
 Frame(TEXT("observer"),TEXT("complete"));
 TestEqual(TEXT("native and observer use the same confirmed movement"),Label(TEXT("OperatorActionHint")),Review()->GetStringField(TEXT("movement_summary")));
 ++S.Epoch;
 TestFalse(TEXT("reset clears observer plan"),Review()->GetBoolField(TEXT("plan_confirmed")));
 --S.Epoch;
 B.WeighingCount=R.Materials[3].Weighing=88;B.ConnectorCount=P.ResidualCount=R.Materials[3].SupplyConnector=12;
 B.SourceCount=B.InventorySourceCount=R.Materials[3].Source=10;B.TotalCount=110;A.TargetMassKg=A.Entries[0].TargetKg=D.TargetKg;
 Service->RecordRecoveryReview(FPlatformTime::Seconds());
 Bridge.Batch.CheckKey=Service->RecoveryReviewKey();Bridge.Batch.CheckToken=TEXT("fixture-proof");
 TestTrue(TEXT("shared service admits checked recovery"),Bridge.Batch.Checked(*Service));
 const auto Text=ProcessOperatingReadout::Movement(Run,S,Bridge.Batch.Checked(*Service));
 TestEqual(TEXT("resume only the connector"),Text,FString(TEXT("원료 D · D 연결부 → WH-101 · 남은 12개")));
 Frame(TEXT("resume"),TEXT("complete"));
 TestEqual(TEXT("web movement matches native"),Bridge.Batch.Describe(*Service,FPlatformTime::Seconds())->GetObjectField(TEXT("recovery"))->GetStringField(TEXT("movement_summary")),Text);
 A.MixerAppliedSimulationSeconds=1;A.MixingDurationSeconds=1;A.MixingElapsedSeconds=.21;A.TargetMixerRPM=15;
 TestTrue(TEXT("recovery uses recipe RPM and actual remainder"),ProcessOperatingReadout::Movement(Run,S,true).Contains(TEXT("15 RPM으로 남은 0.79 해석초")));
 R.ForeignIds.Add(109);R.ForeignSuppliers.Add(4);R.ForeignRegions.Add(TEXT("WH-101"));
 TestFalse(TEXT("foreign invalidates checked receipt"),Bridge.Batch.Checked(*Service));
 TestTrue(TEXT("same block reason"),Run.CanRecover(M,FPlatformTime::Seconds()).Contains(TEXT("WH-101")));
 Frame(TEXT("foreign"),TEXT("complete"));
 TestFalse(TEXT("stale stop cannot show completion"),Frame(TEXT("stale"),TEXT("complete"),4.)->GetStringField(TEXT("stop_reason")).Contains(TEXT("완료")));
 // Exercise production readouts and wire formatting against one observed cohort per frame.

 // GPU recording 7484E37F, epoch 2: ID 7 in connector, ID 9 upstream.
 {
  const auto SavedRun=A;const auto SavedFrame=S;
  auto& Material=R.Materials[0];
  Material.Supplier=0;Material.Source=1;Material.Weighing=9;Material.SupplyConnector=1;
  Material.PassedIds={0,1,2,3,4,5,6,7,8,10};Material.SupplyConnectorIds={7};
  R.ForeignIds.Reset();R.ForeignSuppliers.Reset();R.ForeignRegions.Reset();
  S.SequentialBatch.ActiveSupplier=A.ActiveSupplier=0;
  A.Entries[0].Supplier=0;A.Entries[0].DisplayName=TEXT("A");A.LockedTargetCounts.Init(0,6);A.LockedTargetCounts[0]=10;
  B.SourceCount=1;B.ConnectorCount=1;B.WeighingCount=9;B.TotalCount=11;B.DoseFinalized=false;
  A.StopInventory=R;A.StopConfirmedSeconds=29.583999253;S.PhysicalSeconds=A.StopConfirmedSeconds;
  R.ObservedSeconds=B.ObservedSimulationSeconds=S.PhysicalSeconds;
  Frame(TEXT("compute-before"),TEXT("complete"));
  const int32 HistoryBefore=M.History.Num();
  S.RequestedRunning=true;S.Execution=EPlantExecutionState::Running;
  S.PhysicalSeconds=29.603679252;R.ObservedSeconds=B.ObservedSimulationSeconds=S.PhysicalSeconds;
  auto CheckPreview=[&](const TCHAR* Scenario,const TCHAR* Expected,double Age=0.){
   Frame(Scenario,TEXT("none"),Age);
   const auto Info=Review();const FString Hint=Label(TEXT("OperatorActionHint"));
   TestTrue(Scenario,Hint.Contains(Expected)&&Info->GetStringField(TEXT("movement_summary")).Contains(Expected));
   TestFalse(TEXT("preview grants no native resume"),CastChecked<UButton>(Widget->GetWidgetFromName(TEXT("ResumeBatch")))->GetIsEnabled());
   TestFalse(TEXT("preview grants no web review"),Info->GetBoolField(TEXT("checked"))||Info->GetBoolField(TEXT("plan_confirmed")));
  };
  CheckPreview(TEXT("compute-after"),TEXT("자동 투입 대기 · A 연결부 → WH-101 · 남은 1개"));
  Material.SupplyConnectorIds={8};
  CheckPreview(TEXT("compute-moved"),TEXT("정지 후 원료 위치 또는 입자 목록 변경"));
  Material.SupplyConnectorIds={7};
  CheckPreview(TEXT("compute-stale"),TEXT("미확인"),3.);
  TestEqual(TEXT("reading preview enqueues no commands"),M.History.Num(),HistoryBefore);
  A=SavedRun;S=SavedFrame;
 }
 A.Active=false;A.RecoveryPending=false;A.Stage=EProcessAutoStage::WeighingStable;
 A.BatchRevision=B.CaptureRevision=21;A.Epoch=S.Epoch;S.SequentialBatch.ActiveSupplier=A.ActiveSupplier=3;
 A.LockedTargetCounts.Init(0,6);A.LockedTargetCounts[3]=10;
 S.SequentialBatch.Materials.SetNum(6);
 auto& Material=S.SequentialBatch.Materials[3];auto& Obs=Material.Weighing;
 Obs.Capture=A.BatchRevision;Obs.Seconds=Obs.LoadSeconds=S.PhysicalSeconds;
 auto Result=[&](const TCHAR* File,const TCHAR* Expect){
  const auto Native=ProcessOperatingReadout::WeighingResult(S,A,3);
  TestTrue(File,Native.Status.Contains(Expect));
  const auto Packet=Frame(File,TEXT("none"));
  const auto* Wire=Packet->GetArrayField(TEXT("materials")).FindByPredicate([](const auto& Value){return Value->AsObject()->GetStringField(TEXT("id"))==TEXT("supply-d");});
  if(TestNotNull(TEXT("selected supply row published"),Wire)){
   TestEqual(TEXT("shared native / wire outcome"),(*Wire)->AsObject()->GetStringField(TEXT("weighing_line")),Native.Status);
   TestTrue(TEXT("UMG shows shared outcome"),Label(TEXT("WeighingComparison")).Contains(Native.Status));
  }
 };
 Obs.ArrivedCount=10;Obs.ArrivedKg=Obs.LoadKg=10*S.SourceKg(3);Material.FinalSimulationSeconds=S.PhysicalSeconds;
 Result(TEXT("count-exact"),TEXT("목표 일치 · 계량 확정"));
 Obs.ArrivedCount=11;Obs.ArrivedKg=Obs.LoadKg=11*S.SourceKg(3);
 Result(TEXT("count-over-confirmed"),TEXT("1개 초과 · 허용 범위 밖 · 실측량으로 계량 확정"));
 Material.FinalSimulationSeconds=-1;Obs.Rejected=true;
 Result(TEXT("count-rejected"),TEXT("1개 초과 · 계량 확정 거부"));
 Obs.Rejected=false;A.LockedTargetCounts[3]=0;A.Entries[0].TargetKg=.1;A.Entries[0].ToleranceKg=.002;
 Material.FinalSimulationSeconds=S.PhysicalSeconds;Obs.ArrivedKg=Obs.LoadKg=.0995;
 Result(TEXT("mass-in-range"),TEXT("0.5 g 미달 · 허용 범위 내"));
 Obs.ArrivedKg=Obs.LoadKg=.097;
 Result(TEXT("mass-under-confirmed"),TEXT("3 g 미달 · 허용 범위 밖 · 실측량으로 계량 확정"));
 Material.FinalSimulationSeconds=-1;Obs.Seconds=S.PhysicalSeconds-1;
 Result(TEXT("unpaired"),TEXT("현재 도착 미확인"));
 TestTrue(TEXT("rendering does not send commands"),M.History.IsEmpty());
 return true;
}
#endif
