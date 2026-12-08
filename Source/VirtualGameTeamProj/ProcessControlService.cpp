#include "ProcessControlService.h"
#include "PlantDoseValidation.h"
#include "PlantDoseTrace.h"
#include "PowderPlantTest.h"
#include "ProcessPlantBinding.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
namespace {
FString ParticleSettingsFile(){return FPaths::ProjectSavedDir()/TEXT("ProcessUI/ParticleCounts.json");}
bool SaveParticleSettings(const FString& Directory,const TArray<int32>& Counts,EPlantSimulationMode Mode,const TArray<double>& Diameters){
 auto Json=MakeShared<FJsonObject>();Json->SetNumberField(TEXT("version"),Diameters.IsEmpty()?2:3);
 if(!Diameters.IsEmpty()){
  TArray<TSharedPtr<FJsonValue>> Values;
  for(double Mm:Diameters)Values.Add(MakeShared<FJsonValueNumber>(Mm));
  Json->SetArrayField(TEXT("diameters_mm"),Values);
 }
 Json->SetStringField(TEXT("simulation_mode"),Mode==EPlantSimulationMode::Simplified?TEXT("simplified"):TEXT("formal"));Json->SetStringField(TEXT("data_directory"),Directory);TArray<TSharedPtr<FJsonValue>> Values;for(int32 N:Counts)Values.Add(MakeShared<FJsonValueNumber>(N));Json->SetArrayField(TEXT("counts"),Values);FString Text;FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Text));
 const FString Path=ParticleSettingsFile(),Temp=Path+TEXT(".tmp");IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path),true);
 return FFileHelper::SaveStringToFile(Text,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)&&IFileManager::Get().Move(*Path,*Temp,true,true);
}
}
bool UProcessControlService::LoadParticleCounts(const FString& Directory,TArray<int32>& Counts){
 EPlantSimulationMode Mode;return LoadParticleSettings(Directory,Counts,Mode);
}
bool UProcessControlService::LoadParticleSettings(const FString& Directory,TArray<int32>& Counts,EPlantSimulationMode& Mode,TArray<double>* Diameters){
 FString Text,Stored;TSharedPtr<FJsonObject> Json;double Version=0;const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
 if(!FFileHelper::LoadFileToString(Text,*ParticleSettingsFile())||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Json)||!Json.IsValid()||!Json->TryGetNumberField(TEXT("version"),Version)||(Version!=1&&Version!=2&&Version!=3)||!Json->TryGetStringField(TEXT("data_directory"),Stored)||Stored!=Directory||!Json->TryGetArrayField(TEXT("counts"),Values)||!ProcessPlantBinding::SupportedCount(Values->Num()))return false;
 EPlantSimulationMode ParsedMode=EPlantSimulationMode::Formal;
 if(Version>=2){FString Name;if(!Json->TryGetStringField(TEXT("simulation_mode"),Name)||(Name!=TEXT("formal")&&Name!=TEXT("simplified")))return false;ParsedMode=Name==TEXT("simplified")?EPlantSimulationMode::Simplified:EPlantSimulationMode::Formal;}
 TArray<double> Sizes;
 if(Version==3){
  const TArray<TSharedPtr<FJsonValue>>* Raw=nullptr;
  if(!Json->TryGetArrayField(TEXT("diameters_mm"),Raw)||Raw->Num()!=Values->Num())return false;
  for(const auto& V:*Raw){
   if(!V.IsValid()||V->Type!=EJson::Number||!ProcessRecipe::ValidDiameter(V->AsNumber()))return false;
   Sizes.Add(V->AsNumber());
  }
 }
 TArray<int32> Parsed;for(const auto& Value:*Values){double N=0;if(!Value.IsValid()||!Value->TryGetNumber(N)||!FMath::IsFinite(N)||N<0||N>100000||N!=FMath::FloorToDouble(N))return false;Parsed.Add(int32(N));}Counts=MoveTemp(Parsed);Mode=ParsedMode;if(Diameters)*Diameters=MoveTemp(Sizes);return true;
}

bool UProcessControlService::Attach(APowderPlantTest* Actor)
{
    if(Source.Get()==Actor && State.Connected)return true;
    Detach();
    if(!IsValid(Actor))return false;
    if(!Actor->ClaimControl(this))return false;
    Source=Actor;State.CommandTimeoutSeconds=CommandTimeoutSeconds;State.StopTimeoutSeconds=StopTimeoutSeconds;
    State.TransferPreparationTimeoutSeconds=Actor->TransferPreparationTimeoutSeconds;
    State.TimeoutPolicy=StopFailurePolicy==TEXT("Freeze")?EProcessTimeoutPolicy::Freeze:StopFailurePolicy==TEXT("KeepClosing")?EProcessTimeoutPolicy::KeepClosing:EProcessTimeoutPolicy::Unspecified;
    State.PausePolicy=ManualPausePolicy==TEXT("PreserveRequests")?EProcessPausePolicy::PreserveRequests:ManualPausePolicy==TEXT("CloseThenPause")?EProcessPausePolicy::CloseThenPause:EProcessPausePolicy::Unspecified;
    State.PausedClosePolicy=PausedClosePolicy==TEXT("StopAll")?EProcessPausedClosePolicy::StopAll:PausedClosePolicy==TEXT("RequireStopButton")?EProcessPausedClosePolicy::RequireStopButton:EProcessPausedClosePolicy::Unspecified;
    State.Connect(Actor->GetSimulationSnapshot());AutoRun.Settings=AutoSettings;
    ObserveOperatorWarnings(FPlatformTime::Seconds());return true;
}

void UProcessControlService::Detach()
{
    InvalidateScale();WebLeaseId.Empty();WebLeaseUntil=0;
    CancelAutomatic(TEXT("연결 해제로 자동 실행을 취소했습니다. 정지 적용 응답은 미확인입니다."));
    State.Disconnect(TEXT("연결이 해제되었습니다. 이전 명령 결과는 미확인입니다."));
    if(auto* Actor=Source.Get())Actor->ReleaseControl(this);
    Source.Reset();
}

FProcessControlTransport UProcessControlService::Transport()
{
    return [this](EProcessCommand C,const FString& Id,double V,int64 Epoch,int64& Revision,FString& Error)
    {
        auto* A=Source.Get();
        if(!A || A->ControlOwner.Get()!=this){Error=TEXT("제어 대상 연결이 끊겼습니다.");return false;}
        FPlantInletDoseTarget Meter;
        const auto& Run=AutoRun.State;
        if(State.AutomationDispatch&&Run.Active&&Run.BatchRevision>0&&!Run.DoseFinalized){
            Meter.Capture=Run.BatchRevision;Meter.Supplier=Run.ActiveSupplier;
            Meter.ResumeIsolated=Run.Stage==EProcessAutoStage::RecoveryRun&&(Run.RecoveryNext==EProcessAutoStage::RecoveryClearPressure||
                Run.RecoveryNext==EProcessAutoStage::WeighingStable);
            Meter.Count=Run.LockedTargetCounts.IsValidIndex(Meter.Supplier)?Run.LockedTargetCounts[Meter.Supplier]:0;
            Meter.FullStock=Run.UsesFullStock(Meter.Supplier);Meter.Kg=Run.TargetMassKg;Meter.ToleranceKg=Run.WeighingToleranceKg;
        }
        switch(C){
        case EProcessCommand::Valve:
            if(const int32 Inlet=ProcessPlantBinding::InletIndex(Id);Inlet!=INDEX_NONE)
                return A->SetProcessInlet(Inlet,V!=0,Epoch,Revision,Error,Meter);
            if(Id==TEXT("weigher"))return A->SetWeighingValve(V!=0,Epoch,Revision,Error,!State.AutomationDispatch,State.DispatchDeadline,State.AutomationDispatch?AutoRun.State.BatchRevision:0);
            if(Id==TEXT("receiver"))return A->SetReceiverValve(V!=0,Epoch,Revision,Error,State.AutomationDispatch?AutoRun.State.BatchRevision:0,State.DispatchDeadline);
            if(ProcessPlantBinding::SupplierIndex(Id)!=INDEX_NONE){
                const bool Dose=State.AutomationDispatch&&V!=0&&(State.Snapshot.InletCount||!Run.UsesFullStock(ProcessPlantBinding::SupplierIndex(Id)));
                return A->SetSupplierValve(ProcessPlantBinding::SupplierIndex(Id),V!=0,Epoch,Revision,Error,
                  Dose?(Meter.FullStock?State.Snapshot.SupplyABatch.InitialKg:Run.TargetMassKg):-1,Dose&&!Meter.FullStock?Run.WeighingToleranceKg:0,Dose?AutoRun.State.BatchRevision:0,
                  Dose?State.DispatchRequestId:FGuid(),Dose?FPlatformTime::Seconds()+AutoRun.Settings.StageWallSeconds:0);
            }
            break;
        case EProcessCommand::MixerEnabled:return A->SetMixerEnabled(V!=0,Epoch,Revision,Error,State.AutomationDispatch?AutoRun.State.BatchRevision:0,State.DispatchDeadline);
        case EProcessCommand::MixerRPM:
            if(State.DispatchMixRun)return A->SetLiveMixerRPM(V,Epoch,State.DispatchMixRun,AutoRun.State.MixingDeadlineSimulationSeconds,State.DispatchDeadline,Revision,Error);
            return A->SetMixerRPM(V,Epoch,Revision,Error);
        case EProcessCommand::Pressure:return A->SetGaugePressure(PlantControl::PressureTarget(Id),V,Epoch,Revision,Error,
            State.StagePressureDispatch?AutoRun.PressureTransferId(State.Snapshot):0,State.DispatchDeadline,
            ProcessPlantBinding::SupplierIndex(Id),
            State.StagePressureDispatch?AutoRun.State.BatchRevision:0,AutoRun.State.ActiveSupplier,
            State.StagePressureDispatch&&AutoRun.State.Stage==EProcessAutoStage::OpenFeedInlet);
        case EProcessCommand::FinalizeADose:return A->FinalizeADose(Meter.FullStock?State.Snapshot.SupplyABatch.InitialKg:Run.TargetMassKg,Meter.FullStock?0.:Run.WeighingToleranceKg,AutoRun.State.BatchRevision,Epoch,Revision,Error,State.DispatchDeadline,AutoRun.State.UsesFullStock(AutoRun.State.ActiveSupplier));
        case EProcessCommand::BeginAdditive:return A->BeginAdditive(AutoRun.State.AdditiveScheduled,AutoRun.State.AdditiveDelaySeconds,AutoRun.State.BatchRevision,Epoch,Revision,Error,State.DispatchDeadline,AutoRun.State.AdditiveSupplier);
        case EProcessCommand::BeginB:case EProcessCommand::CombineAB:return A->TransitionBatch(C==EProcessCommand::CombineAB,AutoRun.State.BatchRevision,Epoch,Revision,Error,State.DispatchDeadline,AutoRun.State.NextRegular(AutoRun.State.ActiveSupplier));
        case EProcessCommand::RecoverBatch:return A->RecoverBatch(AutoRun.State.BatchRevision,Epoch,State.DispatchRequestId,Revision,Error,State.DispatchDeadline);
        case EProcessCommand::CaptureABatch:return A->CaptureInitialABatch(Epoch,Revision,Error,AutoRun.State.ActiveSupplier);
        case EProcessCommand::PurgePressure:return A->SetSupplyAPurge(true,V,Epoch,Revision,Error,ProcessPlantBinding::SupplierIndex(Id));
        case EProcessCommand::ReceiverDischargeAir:return A->SetReceiverDischargeAir(V!=0,Epoch,Revision,Error);
        case EProcessCommand::PurgeEnabled:return A->SetSupplyAPurge(false,V,Epoch,Revision,Error,ProcessPlantBinding::SupplierIndex(Id));
        case EProcessCommand::StopAll:return A->RequestAllClosed(Epoch,Revision,Error,State.AutomationDispatch&&Run.Active&&Run.Stage==EProcessAutoStage::InitialStop);
        case EProcessCommand::Resume:return A->SetSimulationRunning(true,Epoch,Revision,Error,Meter);
        case EProcessCommand::Pause:return A->SetSimulationRunning(false,Epoch,Revision,Error);
        }
        Error=TEXT("지원하지 않는 명령입니다.");return false;
    };
}

void UProcessControlService::Tick()
{
    check(IsInGameThread());
    if(auto* A=Source.Get())
    {
        // Function argument evaluation order is unspecified. Read time after the worker snapshot
        // so a publication during the copy cannot appear to come from the future and revoke manual access.
        const auto Snapshot=A->GetSimulationSnapshot();
        const double ObservedAt=FPlatformTime::Seconds();
        State.Observe(Snapshot,ObservedAt,Transport());
        if(TryLoadInitialForeignCharge())return; // Observe the new epoch before issuing commands.
        // Observe the reply before the automatic sequencer can issue its next target or protective stop.
        UpdateWarningScope(ObservedAt);
        ObserveCommandIntent(ObservedAt);
        // A waiting opening needs a fresh service observation, not just a queued bool in the mailbox.
        // Timeout/stale/reset/disconnect records cannot leave an opening armed for a later resume.
        for(const auto& Pair:State.History)
        {
            const auto& R=Pair.Value;
            if((R.Command==EProcessCommand::PurgePressure||R.Command==EProcessCommand::PurgeEnabled)&&R.Epoch==Snapshot.Epoch&&R.Connection==State.Connection&&R.Revision>0){
                const bool Fresh=Snapshot.Validity==EPlantValueValidity::Valid&&ObservedAt>=Snapshot.PublishedWallSeconds&&ObservedAt-Snapshot.PublishedWallSeconds<=2.;
                A->MaintainSupplyAPurge(R.Revision,Fresh&&State.ManualGranted&&!State.IsStopping()&&(R.IsPending()||R.Status==EProcessCommandStatus::Applied));
            }
            if(R.PreparedOpening&&R.Status!=EProcessCommandStatus::Applied&&R.Epoch==Snapshot.Epoch&&R.Connection==State.Connection&&R.Revision>0)
                A->MaintainPreparedOpening(R.Revision,R.IsPending());
        }
    }
    else if(State.Connected){CancelAutomatic(TEXT("해석 Actor 연결 해제로 자동 실행을 취소했습니다."));State.Disconnect(TEXT("장비 연결이 끊겼습니다. 적용 결과를 확인할 수 없습니다."));}
    if(ScaleStage!=EScaleStage::Idle&&!ScaleBlock(FPlatformTime::Seconds()).IsEmpty())InvalidateScale();
    const bool WasActive=AutoRun.State.Active;
    AutoRun.Tick(State,FPlatformTime::Seconds(),[this](EProcessCommand C,const FString& Id,double V){
        TGuardValue<bool> Dispatch(State.AutomationDispatch,true);
        const FGuid Request=FGuid::NewGuid();
        if(C==EProcessCommand::Valve&&Id==TEXT("supply-b")&&V==0)PlantDoseTrace::Write(TEXT("close_send"),1,State.Snapshot.PhysicalSeconds,State.Snapshot.Sequence,State.Snapshot.RequestedControlRevision,State.Snapshot.SupplyABatch.CaptureRevision,(State.Snapshot.SupplyABatch.InitialCount-State.Snapshot.SupplyABatch.InventorySourceCount)*State.Snapshot.ModelParticleMassKg,State.Snapshot.SupplyBBrake.PredictedSpillKg,AutoRun.State.CutoffEstimatedKg,State.Snapshot.PublishedWallSeconds,Request.ToString());
        const auto R=State.Submit(Request,AutoRun.State.Epoch,Id,C,V,FPlatformTime::Seconds(),Transport());
        UE_LOG(LogTemp,Display,TEXT("AUTO_A_COMMAND run=%s request=%s epoch=%lld command=%d equipment=%s value=%.9g revision=%lld time=%.9f status=%s reason=%s"),
          *AutoRun.State.RunId.ToString(),*R.RequestId.ToString(),R.Epoch,int32(C),*Id,V,R.Revision,State.Snapshot.PhysicalSeconds,*FProcessControlMachine::StatusText(R.Status),*R.Message);
        return R;
    });
    if(!AutoRun.State.Active||!AutoRun.State.PressureStageToken.IsValid()||!AutoRun.State.ReceiverPressurePending){
        auto* Actor=Source.Get();
        if(Actor)Actor->RevokeTransferPressure();
        if(auto* R=State.History.Find(AutoRun.State.ReceiverPressureRequest);R&&(R->IsPending()||R->Status==EProcessCommandStatus::Unknown)){
            if(Actor&&R->Connection==State.Connection&&Actor->StagePressureRevokedBeforeUpload(R->Epoch,R->Revision)){
                R->Status=EProcessCommandStatus::Rejected;R->Message=TEXT("단계 종료 또는 보호 닫힘 · 작업자 적용 전 압력 요청 취소");
            }else if(R->IsPending()){
                R->Status=EProcessCommandStatus::Unknown;R->Message=TEXT("단계 종료·정지 우선 · 최종 적용 응답 미확인");
            }
        }
    }
    if(WasActive&&!AutoRun.State.Active&&AutoRun.State.Stage!=EProcessAutoStage::Cancelled)
        if(auto* A=Source.Get())A->EndExceptionScope(AutoRun.State.Stage==EProcessAutoStage::Complete);
    if(WasActive&&!AutoRun.State.Active&&AutoRun.State.Stage==EProcessAutoStage::Cancelled)
        if(auto* A=Source.Get())A->CancelAutomaticControls();
    ObserveOperatorWarnings(FPlatformTime::Seconds());
    if(State.Connected && State.Fresh(FPlatformTime::Seconds())){
        if(TrialHistory.Epoch!=State.Snapshot.Epoch || AutoRun.State.Connection!=State.Connection || TrialHistory.Batch!=AutoRun.State.RunId)
            TrialHistory=FProcessTrialHistory();
        else if(TrialHistory.Batch.IsValid()){
            TrialHistory.Observe(State.Snapshot,AutoRun.State);
            for(const auto& Warning:OperatorWarnings())
                TrialHistory.LinkWarning(Warning.Occurrence,Warning.Key,Warning.Observation,Warning.FirstSimulationSeconds);
        }
    }
}

FProcessCommandRecord UProcessControlService::Request(const FString& Equipment,EProcessCommand Command,double Value,FGuid Id)
{
    if(Command!=EProcessCommand::StopAll&&!WebDispatch&&WebOwnsControl())return State.Submit(Id.IsValid()?Id:FGuid::NewGuid(),State.Snapshot.Epoch,Equipment,Command,Value,FPlatformTime::Seconds(),Transport(),LocalOperatorReason());
    if(Command==EProcessCommand::Pressure&&Equipment==TEXT("receiver")&&AutoRun.State.Active)
        return RequestTransferReceiverPressure(Id.IsValid()?Id:FGuid::NewGuid(),State.Snapshot.Epoch,AutoRun.State.TransferId,Value);
    if(Command==EProcessCommand::StopAll||Command==EProcessCommand::Pause)CancelAutomatic(TEXT("전체 정지 요청으로 자동 실행과 대기 명령을 취소했습니다. 계산 재개만으로 자동 복원하지 않습니다. 배치 상태 확인 후 별도로 재개하세요."));
    Tick();
    return RequestForEpoch(Id.IsValid()?Id:FGuid::NewGuid(),State.Snapshot.Epoch,Equipment,Command,Value);
}

FProcessCommandRecord UProcessControlService::RequestForEpoch(FGuid Id,int64 Epoch,const FString& Equipment,EProcessCommand Command,double Value)
{
    // Reject/replay before any Tick or automatic cancellation: an old request has no side effects.
    if(State.History.Contains(Id)||Epoch!=State.Snapshot.Epoch)return State.Submit(Id,Epoch,Equipment,Command,Value,FPlatformTime::Seconds(),Transport());
    if(Command!=EProcessCommand::StopAll&&!WebDispatch&&WebOwnsControl())return State.Submit(Id,Epoch,Equipment,Command,Value,FPlatformTime::Seconds(),Transport(),LocalOperatorReason());
    if(Command==EProcessCommand::StopAll||Command==EProcessCommand::Pause)CancelAutomatic(TEXT("전체 정지 요청으로 자동 실행과 대기 명령을 취소했습니다."));
    Tick();
    // Snapshot observation can cross a lease deadline or connection/reset boundary.
    // Re-check at dispatch, not only at the network admission point.
    const FString DispatchError=WebDispatch&&Command!=EProcessCommand::StopAll&&!WebOwnsControl()?TEXT("관찰 중 웹 제어권이 만료·해제되었습니다. 명시적으로 다시 가져오세요."):FString();
    auto Result=State.Submit(Id,Epoch,Equipment,Command,Value,FPlatformTime::Seconds(),Transport(),DispatchError);
    if(Command==EProcessCommand::Pressure||Command==EProcessCommand::Valve)RememberIntervention(Result,WebDispatch);
    if(Command==EProcessCommand::MixerRPM&&!AutoRun.State.Active&&(Result.IsPending()||Result.Status==EProcessCommandStatus::Applied)){
        // Individual RPM controls remain authoritative for the next batch too.
        AutoSettings.TargetMixerRPM=Value;AutoRun.Settings=AutoSettings;
    }
    UE_LOG(LogTemp,Display,TEXT("PROCESS_CONTROL request=%s epoch=%lld connection=%lld equipment=%s command=%d value=%.9g status=%s revision=%lld message=%s"),
        *Id.ToString(),Result.Epoch,Result.Connection,*Equipment,int32(Command),Value,*FProcessControlMachine::StatusText(Result.Status),Result.Revision,*Result.Message);
    return Result;
}

bool UProcessControlService::SetAutomaticMixingDuration(double Seconds,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(AutoRun.State.Active){Reason=TEXT("자동 배치 중 혼합 시간은 변경할 수 없습니다.");return false;}
 AutoRun.Settings=AutoSettings;
 if(!AutoRun.SetMixingDuration(Seconds,Reason))return false;
 AutoSettings=AutoRun.Settings;return true;
}
bool UProcessControlService::StartAutomaticA()
{
 FString Why;return StartRecipeExecution(TEXT("normal"),RecipeRevision,Why);
}

FString UProcessControlService::RecipeStartReason(bool Exception,double Now,FString* InputKey) const
{
 if(InputKey)InputKey->Reset();
 const auto* Actor=Source.Get();
 if(Actor&&Actor->SimulationMode==EPlantSimulationMode::Simplified&&Actor->LoadedForeignCharge!=Actor->RequestedForeignCharge){
  if(InputKey)*InputKey=TEXT("charge");
  return TEXT("변경한 이물질 시험 설정은 다음 초기 장입에서 적용됩니다. ① 초기 장입에서 ‘초기 장입 적용·초기화’를 누르세요.");
 }
 if(Actor&&Actor->SnapshotEpoch!=State.Snapshot.Epoch)return TEXT("새 장입을 확인 중입니다.");
 if(!Exception&&SphereExceptionEnabled())return TEXT("정상 실행을 하려면 예외 상황 시험에서 40 mm 구를 끄세요.");
 if(!Exception)return AutoRun.CanStart(State,Now,InputKey);
 const auto Recipe=GetAppliedRecipe();
 if(Recipe.Exception.Kind.IsEmpty()){
  if(!SphereExceptionEnabled())return TEXT("예외 상황 시험에서 40 mm 구를 켜거나 밸브·압력 고장 조건을 설정해 적용하세요.");
  if(!Actor||Actor->SimulationMode!=EPlantSimulationMode::Simplified){
   if(InputKey)*InputKey=TEXT("charge");
   return TEXT("이물질 장입 시험은 ① 초기 장입에서 간이 시뮬레이션을 선택해 적용하세요.");
  }
  return AutoRun.CanStart(State,Now,InputKey);
 }
 FString Field;const auto Invalid=ProcessRecipe::ExceptionError(Recipe,Field);
 if(!Invalid.IsEmpty())return Invalid;
 if(!Source.IsValid()||!State.Connected||State.Snapshot.Validity!=EPlantValueValidity::Valid)return TEXT("최신 해석 작업자 상태를 기다리세요.");
 if(Recipe.Exception.Kind==TEXT("vt_open")&&!State.Snapshot.ValveExceptionSupported)return TEXT("현재 해석 모드 또는 장입 상태에서 전동 VT 열림 고장을 지원하지 않습니다.");
 if(Recipe.Exception.Kind==TEXT("supply_pressure_drop")&&!State.Snapshot.PressureExceptionSupported)return TEXT("현재 해석 모드 또는 장입 상태에서 공급 압력 고장을 지원하지 않습니다.");
 return AutoRun.CanStart(State,Now,InputKey);
}

bool UProcessControlService::StartRecipeExecution(const FString& Mode,int64 AppliedRevision,FString& Reason)
{
 if(AppliedRevision!=RecipeRevision){Reason=TEXT("적용 설정 버전이 변경됐습니다. 시작 전 확인을 다시 보세요.");return false;}
 const bool Exception=Mode==TEXT("exception");
 if(!Exception&&Mode!=TEXT("normal")){Reason=TEXT("지원하지 않는 실행 방식입니다.");return false;}
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 Tick();if(WebDispatch&&!WebOwnsControl()){Reason=TEXT("웹 제어권 없음");return false;}
 AutoRun.Settings=AutoSettings;
 if(AutoRun.State.Active){Reason=TEXT("이미 진행 중인 배치입니다.");return false;}
 const FGuid Id=FGuid::NewGuid();
 auto R=GetAppliedRecipe();auto* Actor=Source.Get();
 Reason=RecipeStartReason(Exception,FPlatformTime::Seconds());
 if(!Reason.IsEmpty())return false;
 auto StartBatch=[&](){const bool OK=AutoRun.Start(Id,State,FPlatformTime::Seconds());if(!OK)Reason=AutoRun.State.Reason;return OK;};
 bool Started=false;
 if(Exception&&!R.Exception.Kind.IsEmpty()){
  FPlantExceptionSnapshot Offer;Offer.BatchId=Id;Offer.Epoch=State.Snapshot.Epoch;Offer.RecipeRevision=AppliedRevision;
  const auto& F=R.Exception;
  Offer.Kind=F.Kind;Offer.Target=F.Target;Offer.Supplier=F.Supplier;Offer.Threshold=F.Arrivals;
  Offer.DurationSeconds=F.DurationSeconds;Offer.PressurePa=F.PressurePa;
  if(!Actor||!Actor->AdmitExceptionStart(Offer,Reason,StartBatch))return false;
  Started=true;
 }else{
  Started=StartBatch();
  if(Started&&Actor)Actor->EndExceptionScope(false,true);
 }
 if(Started){
  AutoRun.State.ExecutionMode=Mode;AutoRun.State.ExecutionRecipeRevision=AppliedRevision;
  if(!Exception)R.Exception=FProcessRecipeException();
  AutoRun.State.RecipeName=R.Name;
  AutoRun.State.RecipeMaterialA=R.MaterialA;AutoRun.State.RecipeMaterialB=R.MaterialB;AutoRun.State.RecipeMaterialC=R.MaterialC;
  AutoRun.State.LockedRecipeJson=ProcessRecipe::Encode(R);
  TrialHistory.Begin(R,AutoRun.State,State.Snapshot,Actor?Actor->LoadedForeignCharge:EPlantForeignCharge::None);
 }else Reason=AutoRun.State.Reason;
 return Started;
}
void UProcessControlService::CancelAutomatic(const FString& Reason)
{
 if(!AutoRun.State.Active)return;
 AutoRun.State.StopRequestedSeconds=State.Snapshot.PhysicalSeconds;AutoRun.Cancel(Reason);State.AutomationActive=false;
 if(auto* A=Source.Get())A->CancelAutomaticControls();
}

bool UProcessControlService::SetAutomaticBatchMode(EProcessBatchMode Mode,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(AutoRun.State.Active||State.IsStopping()){Reason=TEXT("자동 실행·전체 정지 중 배치 설정 변경 불가");return false;}
 if(Mode!=EProcessBatchMode::Full&&Mode!=EProcessBatchMode::TargetMass&&Mode!=EProcessBatchMode::SequentialAB){Reason=TEXT("지원하지 않는 계량 모드");return false;}
 const bool LeavingHopperSequence=!AutoSettings.Entries.IsEmpty();
 if(LeavingHopperSequence){
  AutoSettings.Entries.Reset();AutoSettings.AdditiveEnabled=false;AutoSettings.AdditiveSupplier=2;AutoSettings.AdditiveScheduled=false;AutoSettings.AdditiveDelaySeconds=0;
 }
 if(LeavingHopperSequence||AutoSettings.BatchMode!=Mode||Mode==EProcessBatchMode::Full){
  AutoSettings.RequiredTargetCounts.Init(0,RecipeMetadata.TargetCounts.Num());
  RecipeMetadata.TargetCounts=AutoSettings.RequiredTargetCounts;
 }
 AutoSettings.BatchMode=Mode;AutoRun.Settings=AutoSettings;Reason.Empty();return true;
}
bool UProcessControlService::SetAutomaticTargetMass(double TargetKg,double ToleranceKg,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(!AutoSettings.Entries.IsEmpty()){Reason=TEXT("호퍼 선택 순차 배치는 레시피의 원료 목록에서 변경하세요.");return false;}
 if(AutoRun.State.Active||State.IsStopping()){Reason=TEXT("자동 실행·전체 정지 중 계량 설정 변경 불가");return false;}
 const auto& S=State.Snapshot;
 if(!State.Connected||!S.SupplyABatch.Valid||S.Validity!=EPlantValueValidity::Valid){Reason=TEXT("실제 A 공급 가능량을 확인할 수 없습니다.");return false;}
 Reason=PlantDose::Validate(TargetKg,ToleranceKg,S.SourceKg(0),S.SupplyABatch.InventorySourceCount*S.SourceKg(0));
 if(!Reason.IsEmpty())return false;
 if(AutoSettings.RequiredTargetCounts.IsValidIndex(0)){AutoSettings.RequiredTargetCounts[0]=0;RecipeMetadata.TargetCounts=AutoSettings.RequiredTargetCounts;}
 AutoSettings.TargetMassKg=TargetKg;AutoSettings.WeighingToleranceKg=ToleranceKg;AutoRun.Settings=AutoSettings;return true;
}

bool UProcessControlService::SetAutomaticBTargetMass(double TargetKg,double ToleranceKg,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(!AutoSettings.Entries.IsEmpty()){Reason=TEXT("호퍼 선택 순차 배치는 레시피의 원료 목록에서 변경하세요.");return false;}
 if(AutoRun.State.Active||State.IsStopping()){Reason=TEXT("자동 실행·전체 정지 중 B 설정 변경 불가");return false;}
 const auto& S=State.Snapshot;
 if(!State.Connected||!S.SupplyABatch.Valid||S.Validity!=EPlantValueValidity::Valid){Reason=TEXT("실제 B 공급 가능량 미확인");return false;}
 Reason=PlantDose::Validate(TargetKg,ToleranceKg,S.SourceKg(1),S.SequentialBatch.B.SourceCount*S.SourceKg(1));
 if(!Reason.IsEmpty())return false;
 if(AutoSettings.RequiredTargetCounts.IsValidIndex(1)){AutoSettings.RequiredTargetCounts[1]=0;RecipeMetadata.TargetCounts=AutoSettings.RequiredTargetCounts;}
 AutoSettings.TargetMassBKg=TargetKg;AutoSettings.WeighingToleranceBKg=ToleranceKg;AutoRun.Settings=AutoSettings;return true;
}

bool UProcessControlService::SetAutomaticAdditive(bool Enabled,int32 Supplier,bool Scheduled,double TargetKg,double ToleranceKg,double Delay,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(!AutoSettings.Entries.IsEmpty()){Reason=TEXT("호퍼 선택 순차 배치는 레시피의 원료 목록에서 변경하세요.");return false;}
 if(AutoRun.State.Active||State.IsStopping()){Reason=TEXT("진행 중인 배치의 첨가제 설정은 변경할 수 없습니다.");return false;}
 if(!Enabled){if(AutoSettings.RequiredTargetCounts.IsValidIndex(2)){AutoSettings.RequiredTargetCounts[2]=0;RecipeMetadata.TargetCounts=AutoSettings.RequiredTargetCounts;}AutoSettings.AdditiveEnabled=false;AutoRun.Settings=AutoSettings;Reason.Empty();return true;}
 if(Supplier<2||Supplier>=6){Reason=TEXT("A·B와 중복되지 않는 첨가제 호퍼를 선택하세요.");return false;}
 if(!FMath::IsFinite(Delay)||Delay<0){Reason=TEXT("예약 시각 N은 유한한 0 이상 해석초여야 합니다.");return false;}
 if(Scheduled&&AutoSettings.MixingDurationSeconds>0&&Delay>=AutoSettings.MixingDurationSeconds){Reason=TEXT("예약 시각은 설정 혼합 종료보다 앞서야 합니다.");return false;}
 const auto& S=State.Snapshot;
 if(!State.Connected||S.Validity!=EPlantValueValidity::Valid||!S.SupplyABatch.Valid||!PlantPurgeFor(S,Supplier).Valid||!PlantDoseValveReady(S,Supplier)){Reason=TEXT("첨가제 재고·공급 밸브·공기 작업자 확인값이 없습니다.");return false;}
 Reason=PlantDose::Validate(TargetKg,ToleranceKg,S.SourceKg(Supplier),S.SequentialBatch.Materials.IsValidIndex(Supplier)?S.SequentialBatch.Materials[Supplier].SourceCount*S.SourceKg(Supplier):0);
 if(!Reason.IsEmpty()){Reason=TEXT("첨가제 C: ")+Reason;return false;}
 if(Supplier!=2){
  if(AutoSettings.BatchMode!=EProcessBatchMode::SequentialAB){Reason=TEXT("A·B 순차 모드 또는 호퍼 선택 레시피를 먼저 설정하세요.");return false;}
  auto R=GetAppliedRecipe();R.Mode=EProcessBatchMode::HopperSequence;
  for(int32 I:{0,1,Supplier}){
   auto& E=R.Entries.AddDefaulted_GetRef();E.Supplier=I;E.Additive=I==Supplier;
   E.DisplayName=I==0?R.MaterialA:I==1?R.MaterialB:FString::Printf(TEXT("첨가제 %c"),'A'+I);
   E.TargetKg=I==0?R.TargetAKg:I==1?R.TargetBKg:TargetKg;E.ToleranceKg=I==0?R.ToleranceAKg:I==1?R.ToleranceBKg:ToleranceKg;
  }
  R.AdditiveEnabled=true;R.Scheduled=Scheduled;R.DelaySeconds=Scheduled?Delay:0;return ApplyRecipe(R,Reason);
 }
 if(AutoSettings.RequiredTargetCounts.IsValidIndex(2)){AutoSettings.RequiredTargetCounts[2]=0;RecipeMetadata.TargetCounts=AutoSettings.RequiredTargetCounts;}
 AutoSettings.AdditiveEnabled=true;AutoSettings.AdditiveSupplier=Supplier;AutoSettings.AdditiveScheduled=Scheduled;
 AutoSettings.AdditiveTargetKg=TargetKg;AutoSettings.AdditiveToleranceKg=ToleranceKg;AutoSettings.AdditiveDelaySeconds=Scheduled?Delay:0;
 AutoRun.Settings=AutoSettings;return true;
}

bool UProcessControlService::ResumeAutomaticBatch(){if(WebOwnsControl()&&!WebDispatch)return false;Tick();if(WebDispatch&&!WebOwnsControl())return false;return AutoRun.Recover(State,FPlatformTime::Seconds());}
FString UProcessControlService::RecoveryReviewKey() const
{
 const auto& A=AutoRun.State;const auto& M=State;const auto& P=M.Snapshot;
 return FString::Printf(TEXT("%s|%s|%s|%lld|%lld|%lld|%.17g|%lld"),*A.RunId.ToString(),*M.StopRequest.ToString(),*M.LastRequest.ToString(),M.Connection,P.Epoch,P.RequestedControlRevision,P.PhysicalSeconds,P.Recovery.AcceptedRevision);
}
FString UProcessControlService::RecordRecoveryReview(double Now)
{
    const FString Why=AutoRun.CanRecover(State,Now);
    ReviewedRecoveryKey=Why.IsEmpty()?RecoveryReviewKey():FString();
    return Why;
}
bool UProcessControlService::RecoveryPlanReviewed() const
{
    return !ReviewedRecoveryKey.IsEmpty() && ReviewedRecoveryKey==RecoveryReviewKey();
}
FString UProcessControlService::CheckAutomaticBatch()
{
    Tick();
    const FString Why=RecordRecoveryReview(FPlatformTime::Seconds());
    AutoRun.State.RecoveryReason=Why.IsEmpty()?TEXT("배치 이력 확인 · 명시적인 배치 재개를 기다립니다."):Why;
    return AutoRun.State.RecoveryReason;
}
void UProcessControlService::AbandonAutomaticBatch(){if(WebOwnsControl()&&!WebDispatch)return;const auto Stop=RequestForEpoch(FGuid::NewGuid(),State.Snapshot.Epoch,TEXT("plant"),EProcessCommand::StopAll,0);if(Stop.Status==EProcessCommandStatus::Rejected)return;AutoRun.State.RecoveryAbandoned=true;AutoRun.State.RecoveryPending=false;AutoRun.State.RecoveryReason=TEXT("배치 중단 · 이력 보존 · 새 배치는 초기화 필요");}

FProcessCommandRecord UProcessControlService::RequestTransferReceiverPressure(FGuid Id,int64 Epoch,int64 TransferId,double Pa,FGuid ExpectedBatch,FString ExpectedLease)
{
    if(State.History.Contains(Id)||Epoch!=State.Snapshot.Epoch)return State.Submit(Id,Epoch,TEXT("receiver"),EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport());
    if(!WebDispatch&&WebOwnsControl())return State.Submit(Id,Epoch,TEXT("receiver"),EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport(),LocalOperatorReason());
    if(AutoRun.State.PressureStageToken.IsValid()){
        const auto& A=AutoRun.State;
        return RequestStagePressure(Id,Epoch,WebDispatch?ExpectedBatch:A.RunId,A.PressureStageToken,A.ActiveSupplier,TransferId,TEXT("receiver"),Pa,WebDispatch?&ExpectedLease:nullptr);
    }
    Tick(); // A disconnected or changed source must not accept a late request.
    if(WebDispatch){const auto Why=WebTransferPressureReason(Epoch,ExpectedLease,ExpectedBatch,TransferId,FPlatformTime::Seconds());if(!Why.IsEmpty())return State.Submit(Id,Epoch,TEXT("receiver"),EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport(),Why);}
    auto Result=AutoRun.RequestReceiverPressure(Id,Epoch,TransferId,Pa,State,FPlatformTime::Seconds(),Transport());
    RememberIntervention(Result,WebDispatch);
    return Result;
}


bool UProcessControlService::WebOwnsControl() const
{
 return !WebLeaseId.IsEmpty()&&WebLeaseEpoch==State.Snapshot.Epoch&&FPlatformTime::Seconds()<WebLeaseUntil&&State.Connected;
}
FString UProcessControlService::LocalOperatorReason() const
{
 return WebOwnsControl()?TEXT("현재 조작 주체: 웹 · 브라우저에서 제어권을 반환하세요. 전체 정지는 양쪽에서 가능합니다."):FString();
}
FProcessCommandRecord UProcessControlService::RequestWeb(FGuid Id,int64 Epoch,const FString& Lease,const FString& Equipment,EProcessCommand Command,double Value)
{
 check(IsInGameThread());
 FString Why;
 if(Command!=EProcessCommand::StopAll&&(!WebOwnsControl()||Lease!=WebLeaseId))Why=TEXT("웹 제어권이 없거나 만료되었습니다. 명시적으로 다시 가져오세요.");
 if(Command!=EProcessCommand::StopAll&&AutoRun.State.Active)Why=TEXT("자동 배치 실행 중 일반 웹 수동 명령은 사용할 수 없습니다. 운전 중 압력과 혼합 RPM은 해당 장비의 전용 적용 버튼을 사용하세요.");
 if(!Why.IsEmpty()||Epoch!=State.Snapshot.Epoch||State.History.Contains(Id))return State.Submit(Id,Epoch,Equipment,Command,Value,FPlatformTime::Seconds(),Transport(),Why);
 TGuardValue<bool> Guard(WebDispatch,true);
 return RequestForEpoch(Id,Epoch,Equipment,Command,Value);
}

FString UProcessControlService::WebTransferPressureReason(int64 Epoch,const FString& Lease,FGuid Batch,int64 TransferId,double Now) const
{
 if(!WebOwnsControl()||Lease!=WebLeaseId)return TEXT("웹 제어권 없음 · 제어권을 명시적으로 가져오세요.");
 if(Epoch!=State.Snapshot.Epoch)return TEXT("이전 초기화 세대의 수취 압력 요청입니다.");
 if(!Batch.IsValid()||Batch!=AutoRun.State.RunId)return TEXT("배치 ID 변경 · 이전 배치 압력 요청을 적용하지 않습니다.");
 if(TransferId<=0||TransferId!=AutoRun.State.TransferId||TransferId!=State.Snapshot.Transfer.Id)return TEXT("이송 ID 변경 · 이전 이송 압력 요청을 적용하지 않습니다.");
 return AutoRun.ReceiverPressureUnavailable(State,Now);
}
FProcessCommandRecord UProcessControlService::RequestWebTransferReceiverPressure(FGuid Id,int64 Epoch,const FString& Lease,FGuid Batch,int64 TransferId,double Pa)
{
 check(IsInGameThread());
 const FString Why=WebTransferPressureReason(Epoch,Lease,Batch,TransferId,FPlatformTime::Seconds());
 if(State.History.Contains(Id)||!Why.IsEmpty())return State.Submit(Id,Epoch,TEXT("receiver"),EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport(),Why);
 TGuardValue<bool> Guard(WebDispatch,true);
 return RequestTransferReceiverPressure(Id,Epoch,TransferId,Pa,Batch,Lease);
}

FProcessCommandRecord UProcessControlService::RequestMixSpeed(FGuid Id,int64 Epoch,FGuid Batch,int64 MixRun,double RPM,const FString* WebLease)
{
 check(IsInGameThread());
 if(const auto* Previous=State.History.Find(Id)){
  if(Previous->SpeedBatch!=Batch||Previous->SpeedRun!=MixRun){
   auto R=*Previous;R.Status=EProcessCommandStatus::Rejected;R.Message=TEXT("같은 요청 번호의 배치 또는 혼합 운전이 다릅니다.");return R;
  }
  return State.Submit(Id,Epoch,TEXT("mixer"),EProcessCommand::MixerRPM,RPM,FPlatformTime::Seconds(),Transport());
 }
 Tick();
 const double Now=FPlatformTime::Seconds();
 auto& A=AutoRun.State;
 FString Why=AutoRun.MixSpeedReason(State,Now);
 if(WebLease&&(!WebOwnsControl()||*WebLease!=WebLeaseId))Why=TEXT("웹 제어권을 확인하세요.");
 else if(!WebLease&&WebOwnsControl())Why=LocalOperatorReason();
 else if(!Batch.IsValid()||A.RunId!=Batch||A.Epoch!=Epoch||MixRun<=0||A.ConfirmedMixRun!=MixRun)
  Why=TEXT("대상 배치 또는 혼합 운전이 변경되었습니다. 현재 혼합기에서 다시 입력하세요.");
 else if(!FMath::IsFinite(RPM)||RPM<=0||RPM>PlantControl::MaxRPM||float(RPM)==0.f)
  Why=TEXT("0 초과 30 이하 RPM을 입력하세요. 정지하려면 전체 정지를 사용하세요.");
 TGuardValue<bool> Automatic(State.AutomationDispatch,true);
 TGuardValue<int64> Scope(State.DispatchMixRun,MixRun);
 auto R=State.Submit(Id,Epoch,TEXT("mixer"),EProcessCommand::MixerRPM,RPM,Now,Transport(),Why);
 R.SpeedBatch=Batch;State.History.FindChecked(Id).SpeedBatch=Batch;
 if(R.IsPending())A.SpeedRequest=Id;
 return R;
}

FProcessCommandRecord UProcessControlService::RequestStagePressure(FGuid Id,int64 Epoch,FGuid Batch,FGuid Stage,int32 Supplier,int64 TransferId,const FString& Equipment,double Pa,const FString* WebLease)
{
 check(IsInGameThread());
 if(const auto* Existing=State.History.Find(Id)){
  if(Existing->PressureBatch!=Batch||Existing->PressureStage!=Stage||Existing->PressureSupplier!=Supplier||Existing->PressureTransfer!=TransferId){
   auto R=*Existing;R.Status=EProcessCommandStatus::Rejected;R.Message=TEXT("같은 요청 ID의 압력 대상 단계가 달라졌습니다.");return R;
  }
  return State.Submit(Id,Epoch,Equipment,EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport());
 }
 Tick();
 const auto& A=AutoRun.State;
 FString Why;
 if(WebLease&&(!WebOwnsControl()||*WebLease!=WebLeaseId))Why=TEXT("웹 제어권을 다시 확인하세요.");
 else if(!WebLease&&WebOwnsControl())Why=LocalOperatorReason();
 else if(!A.Active||!Stage.IsValid()||Stage!=A.PressureStageToken||Batch!=A.RunId||Epoch!=A.Epoch||Supplier!=A.ActiveSupplier||
         TransferId!=AutoRun.PressureTransferId(State.Snapshot))Why=TEXT("압력 요청의 배치·공급원·단계가 변경되었습니다. 현재 구간에서 다시 입력하세요.");
 if(!Why.IsEmpty())return State.Submit(Id,Epoch,Equipment,EProcessCommand::Pressure,Pa,FPlatformTime::Seconds(),Transport(),Why);
 auto Result=AutoRun.RequestStagePressure(Id,Epoch,TransferId,Pa,State,FPlatformTime::Seconds(),Transport(),Equipment);
 RememberIntervention(Result,WebLease!=nullptr||WebDispatch);
 return Result;
}

bool UProcessControlService::ApplyParticleCounts(const TArray<int32>& Counts,FString& Reason){
 return ApplyParticleSettings(Counts,Source.IsValid()?Source->SimulationMode:EPlantSimulationMode::Formal,Reason);
}
bool UProcessControlService::ApplyParticleSettings(const TArray<int32>& Counts,EPlantSimulationMode Mode,FString& Reason,const TArray<double>& Diameters){
 check(IsInGameThread());auto* Actor=Source.Get();
 if(!Actor){Reason=TEXT("연결된 설비가 없습니다.");return false;}
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 Reason=ParticleChargeReason();if(!Reason.IsEmpty())return false;
 if(Counts.Num()!=Actor->GetInitialParticleCounts().Num()||Counts.ContainsByPredicate([](int32 N){return N<0||N>100000;})){
  Reason=TEXT("호퍼별 0~100,000개 정수가 필요합니다.");return false;
 }
 if(!Diameters.IsEmpty()&&(Diameters.Num()!=Counts.Num()||Diameters.ContainsByPredicate([](double Mm){return !ProcessRecipe::ValidDiameter(Mm);}))){
  Reason=TEXT("각 호퍼의 입자 지름을 2 mm 이상 20 mm 미만으로 입력하세요.");return false;
 }
 const auto Previous=Actor->NextChargeDiameterMm;
 if(!Diameters.IsEmpty())Actor->NextChargeDiameterMm=Diameters;
 if(!Actor->SetParticleSimulationSettings(Counts,Mode,Reason)){Actor->NextChargeDiameterMm=Previous;return false;}
 // The actor reset changes the epoch and cancels old pending/automatic operations.
 AutoRun.Cancel(TEXT("입자·시뮬레이션 설정 변경으로 초기화했습니다."));State.AutomationActive=false;
 Tick();
 if(!SaveParticleSettings(Actor->DataDirectory,Counts,Mode,Actor->NextChargeDiameterMm)){Reason=TEXT("입자·시뮬레이션 설정은 적용했지만 설정 파일 저장에 실패했습니다.");return true;}
 Reason=TEXT("입자·시뮬레이션 설정 적용·초기화 완료. 레시피는 유지됩니다.");return true;
}
