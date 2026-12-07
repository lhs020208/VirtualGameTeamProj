#if WITH_DEV_AUTOMATION_TESTS
#include "ProcessControlService.h"
#include "ProcessControlUI.h"
#include "ProcessUIStateAdapter.h"
#include "ProcessPlantBinding.h"
#include "PowderPlantTest.h"
#include "ProcessWebCommands.h"
#include "ProcessWebSnapshot.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Components/EditableTextBox.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "HAL/FileManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChargeSetupTest,"ProcessUI.ChargeSetup.OperatorParity",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FChargeSetupTest::RunTest(const FString&)
{
 UWorld::InitializationValues Init;
 Init.AllowAudioPlayback(false).CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false);
 auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Init);
 if(!TestNotNull(TEXT("CPU UI world"),World))return false;
 GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
 ON_SCOPE_EXIT{World->DestroyWorld(false);GEngine->DestroyWorldContext(World);};
 World->InitializeActorsForPlay(FURL());
 auto* PC=World->SpawnActor<APlayerController>();PC->SetPlayer(NewObject<ULocalPlayer>(GEngine));
 auto* BP=LoadClass<UUserWidget>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/UI/WBP_ProcessUIV2.WBP_ProcessUIV2_C"));
 auto* W=BP?CreateWidget<UUserWidget>(PC,BP):nullptr;
 if(!TestNotNull(TEXT("plant 2D widget"),W))return false;
 auto* Service=NewObject<UProcessControlService>(World);auto& M=Service->State;auto& S=M.Snapshot;
 // Bind without finishing the deferred spawn or starting the actor/worker.
 auto* Actor=World->SpawnActorDeferred<APowderPlantTest>(APowderPlantTest::StaticClass(),FTransform::Identity);
 if(!TestTrue(TEXT("inert actor bound"),Service->Attach(Actor)))return false;
 Actor->SnapshotEpoch=1;Actor->Running=false;S.RequestedRunning=false; // Paused actor and service observation represent the same initialization.
 M.Connected=M.ManualGranted=true;M.Connection=1;M.StopStage=EProcessStopStage::Complete;
 S.Epoch=S.Sequence=1;S.Execution=EPlantExecutionState::Paused;S.Validity=EPlantValueValidity::Valid;S.PublishedWallSeconds=FPlatformTime::Seconds();
 S.SourceActorPath=ProcessPlantBinding::SourcePath(ProcessPlantBinding::LowPolyMap);S.GPUDevice=TEXT("CPU fixture");
 S.RequestedSuppliers.Init(false,6);S.InitialSupplierCounts.Init(0,6);S.InitialSupplierCounts[3]=100;S.TotalParticleCount=100;S.EquipmentOnly=false;S.AppliedRPMValid=true;
 S.SupplyABatch.Valid=S.SupplyABatch.Supported=true;S.SequentialBatch.Materials.SetNum(6);
 auto& D=S.SequentialBatch.Materials[3];D.InitialCount=D.SourceCount=100;
 S.SupplierParticleMassKg.Init(ProcessRecipe::GrainKg(4),6);S.ModelParticleMassKg=S.SourceKg(3);S.SupplierDiametersMm.Init(4,6);S.SupplierDiametersMm[1]=3;S.SupplierParticleMassKg[1]=ProcessRecipe::GrainKg(3);
 S.WeighingMass.Validity=S.PipeMass.Validity=S.ReceiverMass.Validity=EPlantValueValidity::Valid;
 S.SupplyAPurge.Valid=S.SupplyAPurge.Supported=S.SupplyDPurge.Valid=S.SupplyDPurge.Supported=true;
 S.DoseCutoff.Supported=S.FeedPreparation.Enabled=S.MixerFeed.Supported=S.MixerFeed.Valid=true;
 S.ValveActuators.SetNum(8);
 FProcessRecipe Recipe;Recipe.Name=TEXT("CPU D 60");Recipe.Mode=EProcessBatchMode::HopperSequence;Recipe.TargetRPM=15;Recipe.MixingSeconds=2;
 Recipe.DiameterMm=S.SupplierDiametersMm;Recipe.TargetCounts.Init(0,6);Recipe.TargetCounts[3]=60;
 FProcessFeedEntry Entry;Entry.Supplier=3;Entry.DisplayName=TEXT("시험 D");Entry.TargetKg=60*S.SourceKg(3);Recipe.Entries.Add(Entry);
 FString Why;
 if(!TestTrue(TEXT("apply count recipe"),Service->ApplyRecipe(Recipe,Why))){AddError(Why);return false;}
 auto* Adapter=NewObject<UProcessUIStateAdapter>(World);auto* UI=NewObject<UProcessControlUI>(World);
 if(!Adapter->Attach(W,nullptr)||!UI->Attach(W,Service)){AddError(TEXT("UMG setup"));return false;}
 ON_SCOPE_EXIT{UI->Detach();Adapter->Detach();};
 UI->ToggleParticleSettings();
 auto Text=[&](const TCHAR* Id){return CastChecked<UTextBlock>(W->GetWidgetFromName(Id))->GetText().ToString();};
 ProcessWebCommands::FBridge Bridge;
 FString Dir;if(!FParse::Value(FCommandLine::Get(),TEXT("ChargeSetupExport="),Dir))Dir=FPaths::ProjectSavedDir()/TEXT("ChargeSetupValidation/frames");
 IFileManager::Get().MakeDirectory(*Dir,true);
 auto Frame=[&](const TCHAR* Name,double Age=0.){
  const double Now=FPlatformTime::Seconds();++S.Sequence;S.PublishedWallSeconds=Now-Age;UI->Refresh();
  ProcessWebSnapshot::FContext C;C.RunId=TEXT("charge-test");C.PublisherId=TEXT("cpu-test");C.PublicationSequence=S.Sequence;
  C.ActualActorPath=S.SourceActorPath;C.Control=Bridge.Describe(Service,true,Now);C.StopStage=TEXT("complete");
  C.BlockReason=Service->AutoRun.CanStart(M,Now);
  const auto Flow=C.Control->GetObjectField(TEXT("batch_workflow"));
  TestEqual(FString(Name)+TEXT(" charge row on both screens"),Text(TEXT("ChargeComparison3")),Flow->GetArrayField(TEXT("charge_comparison"))[3]->AsString());
  TestEqual(FString(Name)+TEXT(" same scale reading"),Text(TEXT("ScaleStatus")),Flow->GetStringField(TEXT("scale_status")));
  TestTrue(TEXT("write mock envelope"),FFileHelper::SaveStringToFile(ProcessWebSnapshot::Serialize(C,&S,&Service->AutoRun.State,Now),*(Dir/(FString(Name)+TEXT(".json"))),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
 };
 Frame(TEXT("idle"));
 TestTrue(TEXT("stock not target"),Text(TEXT("ChargeComparison3")).Contains(TEXT("처음 담을 양 100개 · 현재 재고 100개 · 이번 배치에서 보낼 양 60개")));
 UI->ClearParticleDraft();TestTrue(TEXT("clear changes only draft"),S.InitialSupplierCounts[3]==100&&Service->GetAppliedRecipe().TargetCounts[3]==60);
 auto NewGrain=Recipe;NewGrain.DiameterMm[3]=2;NewGrain.Entries[0].TargetKg=60*ProcessRecipe::GrainKg(2);
 TestFalse(TEXT("different stored diameter requires an explicit conversion"),Service->ApplyRecipe(NewGrain,Why));
 TestTrue(TEXT("rejection preserves current mass, inventory and applied goal"),S.SourceKg(3)==ProcessRecipe::GrainKg(4)&&S.InitialSupplierCounts[3]==100&&Service->GetAppliedRecipe().DiameterMm[3]==4&&Service->GetAppliedRecipe().TargetCounts[3]==60);
 TestTrue(TEXT("converted common diameter recipe accepted"),Service->ApplyRecipe(Recipe,Why));
 D.SourceCount=40;Frame(TEXT("short"));
 TestTrue(TEXT("admission uses present stock"),Service->AutoRun.CanStart(M,FPlatformTime::Seconds()).Contains(TEXT("목표 60개 / 현재 40개")));
 TestTrue(TEXT("start reason in native widget"),Text(TEXT("OperatorActionHint")).Contains(TEXT("목표 60개 / 현재 40개")));
 D.SourceCount=100;
 Service->AutoRun.State.Active=true;
 TestFalse(TEXT("running batch protects charge"),Service->ApplyParticleCounts({0,0,0,100,0,0},Why));
 Service->AutoRun.State.Active=false;Service->AutoRun.State.RecoveryPending=true;
 TestFalse(TEXT("recoverable batch protects charge"),Service->ApplyParticleCounts({0,0,0,0,0,0},Why));Service->AutoRun.State.RecoveryPending=false;
 TestEqual(TEXT("blocked reset leaves epoch"),S.Epoch,int64(1));
 UI->AdvanceScaleCheck();Frame(TEXT("zero"));
 UI->AdvanceScaleCheck();Frame(TEXT("load"));
 TestTrue(TEXT("100 g test only"),Text(TEXT("ScaleStatus")).Contains(TEXT("시험 표시값 100 g"))&&S.WeighingMass.Kg==0);
 TestFalse(TEXT("repeat load rejected"),Service->StepScale(TEXT("scale_load"),Why));
 UI->AdvanceScaleCheck();Frame(TEXT("removed"));
 TestFalse(TEXT("not complete on removal"),Text(TEXT("ScaleStatus")).Contains(TEXT("완료")));
 UI->AdvanceScaleCheck();Frame(TEXT("finish"));TestTrue(TEXT("confirmed return"),Text(TEXT("ScaleStatus")).Contains(TEXT("모델 계량 확인 완료")));
 UI->AdvanceScaleCheck();UI->AdvanceScaleCheck();UI->CancelScaleCheck();Frame(TEXT("cancel"));
 TestTrue(TEXT("cancel clears virtual load"),Text(TEXT("ScaleStatus")).Contains(TEXT("확인 전 · 시험 표시값 0 g")));
 S.InWeighingHopper=1;S.WeighingMass.Kg=.00000001;Frame(TEXT("one"));TestFalse(TEXT("one particle blocks zero"),Service->StepScale(TEXT("scale_zero"),Why));
 TestTrue(TEXT("one residual shown"),Why.Contains(TEXT("입자 1개 남음")));
 S.InWeighingHopper=0;S.WeighingMass.Kg=0;
 Service->StepScale(TEXT("scale_zero"),Why);Service->StepScale(TEXT("scale_load"),Why);Frame(TEXT("stale"),4);
 TestFalse(TEXT("stale blocks next step"),Service->StepScale(TEXT("scale_remove"),Why));
 ++S.Epoch;S.PublishedWallSeconds=FPlatformTime::Seconds();TestFalse(TEXT("old check invalid after reset"),Service->StepScale(TEXT("scale_remove"),Why));
 Service->InvalidateScale();S.InitialSupplierCounts[3]=S.TotalParticleCount=D.SourceCount=D.InitialCount=0;S.EquipmentOnly=true;Frame(TEXT("empty"));
 TestTrue(TEXT("equipment only explains charge"),Service->AutoRun.CanStart(M,FPlatformTime::Seconds()).Contains(TEXT("전체 0개")));
 S.Execution=EPlantExecutionState::Running;S.RequestedRunning=true;S.RequestedRPM=15;
 TestTrue(TEXT("equipment-only running supports manual D valve"),M.UnavailableReason(TEXT("supply-d"),EProcessCommand::Valve,1,FPlatformTime::Seconds()).IsEmpty());
 TestTrue(TEXT("equipment-only running supports manual mixer"),M.UnavailableReason(TEXT("mixer"),EProcessCommand::MixerEnabled,1,FPlatformTime::Seconds()).IsEmpty());
 TestTrue(TEXT("no plant or batch mutations from scale"),M.History.IsEmpty()&&!Service->AutoRun.State.RunId.IsValid()&&M.Snapshot.PhysicalSeconds==0&&Service->GetAppliedRecipe().TargetCounts[3]==60);
 return true;
}
#endif
