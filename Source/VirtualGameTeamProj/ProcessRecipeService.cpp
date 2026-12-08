#include "ProcessControlService.h"
#include "PowderPlantTest.h"

FProcessRecipe UProcessControlService::GetAppliedRecipe() const
{
 FProcessRecipe R=RecipeMetadata;
 const auto& S=AutoSettings;R.Entries=S.Entries;R.SupplierFeedPa=S.SupplierFeedPa;
 if(!S.Entries.IsEmpty()){
  R.Mode=EProcessBatchMode::HopperSequence;R.MixingSeconds=S.MixingDurationSeconds;R.TargetRPM=S.TargetMixerRPM;
  R.Scheduled=S.AdditiveScheduled;R.DelaySeconds=S.AdditiveDelaySeconds;R.AdditiveEnabled=S.AdditiveEnabled;
  R.FeedPressurePa=S.FeedPressurePa;R.TransferPressurePa=S.TransferPressurePa;return R;
 }
 R.Mode=S.BatchMode;R.TargetAKg=R.ToleranceAKg=R.TargetBKg=R.ToleranceBKg=0;
 R.AdditiveEnabled=R.Scheduled=false;R.TargetCKg=R.ToleranceCKg=R.DelaySeconds=0;
 if(R.Mode!=EProcessBatchMode::Full){R.TargetAKg=S.TargetMassKg;R.ToleranceAKg=S.WeighingToleranceKg;}
 if(R.Mode==EProcessBatchMode::SequentialAB){R.TargetBKg=S.TargetMassBKg;R.ToleranceBKg=S.WeighingToleranceBKg;R.AdditiveEnabled=S.AdditiveEnabled;}
 if(R.AdditiveEnabled){R.TargetCKg=S.AdditiveTargetKg;R.ToleranceCKg=S.AdditiveToleranceKg;R.Scheduled=S.AdditiveScheduled;R.DelaySeconds=R.Scheduled?S.AdditiveDelaySeconds:0;}
 R.FeedPressurePa=S.FeedPressurePa;R.TransferPressurePa=S.TransferPressurePa;
 R.TargetRPM=S.TargetMixerRPM!=0?S.TargetMixerRPM:State.Snapshot.RequestedRPM;R.MixingSeconds=S.MixingDurationSeconds;return R;
}
TArray<double> UProcessControlService::LoadedDiametersMm() const
{
 const auto& P=State.Snapshot;
 if(!State.Connected||P.Validity!=EPlantValueValidity::Valid||P.SupplierDiametersMm.Num()!=6||
    P.SupplierDiametersMm.ContainsByPredicate([](double Mm){return !ProcessRecipe::ValidDiameter(Mm);}))return {};
 return P.SupplierDiametersMm;
}
bool UProcessControlService::ApplyRecipe(const FProcessRecipe& R,FString& Reason)
{
 check(IsInGameThread());
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 if(AutoRun.State.Active||State.AutomationActive||State.IsStopping()){
  Reason=TEXT("자동 배치 또는 전체 정지 처리 중에는 레시피를 적용할 수 없습니다. 이번 실행 설정은 유지됩니다.");return false;
 }
 Reason=ProcessRecipe::Validate(R,true);if(!Reason.IsEmpty())return false;
 if(!R.DiameterMm.IsEmpty() && ProcessRecipe::NeedsDiameterReview(R,LoadedDiametersMm())){
  Reason=TEXT("호퍼별 현재 장입 지름을 확인하고 환산된 목표 개수·g를 적용하세요.");return false;
 }
 // Validate everything before assigning. Never Tick, Request, access the worker or issue RPM here.
 auto Next=AutoSettings;Next.RequiredTargetCounts=R.TargetCounts;Next.RequiredDiametersMm=R.DiameterMm;Next.BatchMode=R.Mode;Next.TargetMassKg=R.TargetAKg;Next.WeighingToleranceKg=R.ToleranceAKg;
 Next.TargetMassBKg=R.TargetBKg;Next.WeighingToleranceBKg=R.ToleranceBKg;Next.AdditiveEnabled=R.AdditiveEnabled;
 Next.AdditiveSupplier=2;Next.AdditiveTargetKg=R.TargetCKg;Next.AdditiveToleranceKg=R.ToleranceCKg;
 Next.AdditiveScheduled=R.Scheduled;Next.AdditiveDelaySeconds=R.DelaySeconds;Next.TargetMixerRPM=R.TargetRPM;Next.MixingDurationSeconds=R.MixingSeconds;
 Next.FeedPressurePa=R.FeedPressurePa;Next.TransferPressurePa=R.TransferPressurePa;
 Next.Entries=R.Entries;Next.SupplierFeedPa=R.SupplierFeedPa;
 if(R.Mode==EProcessBatchMode::HopperSequence){
  Next.BatchMode=EProcessBatchMode::SequentialAB;
  for(const auto& E:R.Entries)if(E.Enabled&&E.Additive){
   Next.AdditiveSupplier=E.Supplier;Next.AdditiveTargetKg=E.TargetKg;Next.AdditiveToleranceKg=E.ToleranceKg;
  }
 }
 AutoSettings=Next;AutoRun.Settings=Next;RecipeMetadata=R;++RecipeRevision;
 // Inventory and representable particle mass remain checked by the existing CanStart path.
 return true;
}

bool UProcessControlService::SphereExceptionEnabled() const
{
 const auto* Actor=Source.Get();
 return Actor&&Actor->SimulationMode==EPlantSimulationMode::Simplified&&Actor->RequestedForeignCharge==EPlantForeignCharge::Spheres40mmAB;
}

FString UProcessControlService::SphereExceptionChangeReason() const
{
 const auto* Actor=Source.Get();
 if(!Actor||Actor->SimulationMode!=EPlantSimulationMode::Simplified)return TEXT("40 mm 구는 간이 시뮬레이션에서 사용할 수 있습니다.");
 return ParticleChargeReason();
}

bool UProcessControlService::SetSphereException(bool Enabled,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 Reason=SphereExceptionChangeReason();if(!Reason.IsEmpty())return false;
 auto* Actor=Source.Get();
 Actor->RequestedForeignCharge=Enabled?EPlantForeignCharge::Spheres40mmAB:EPlantForeignCharge::None;
 TryLoadInitialForeignCharge();
 Reason=Actor->Error;
 return Reason.IsEmpty();
}

bool UProcessControlService::TryLoadInitialForeignCharge()
{
 auto* Actor=Source.Get();
 if(!Actor||Actor->SimulationMode!=EPlantSimulationMode::Simplified||Actor->RequestedForeignCharge==Actor->LoadedForeignCharge)return false;
 // A protective stop can advance the solver while confirming closure, even before the first run.
 const bool InitialChargeIntact=!Actor->HasOperatedSinceInitialCharge&&(State.InStartupStandby()||State.ConfirmedStop());
 if(!InitialChargeIntact||!ParticleChargeReason().IsEmpty())return false;
 Actor->ResetSimulation();
 return true;
}

FString UProcessControlService::ParticleChargeReason() const
{
 if(!Source.IsValid()||!State.Connected)return TEXT("해석 Actor 연결 대기");
 if(AutoRun.State.Active||AutoRun.State.RecoveryPending||State.AutomationActive||State.IsStopping())return TEXT("실행 또는 복구할 배치가 있습니다. 완료하거나 전체 정지 후 배치 포기를 확인하세요.");
 if(Source->SnapshotEpoch!=State.Snapshot.Epoch || Source->Running)return TEXT("계산 중이거나 새 설비 상태 확인 중입니다. 장입은 설정 대기 또는 전체 정지 확인 후 가능합니다.");
 if(!State.InStartupStandby() && (State.Snapshot.Execution!=EPlantExecutionState::Paused||State.StopStage!=EProcessStopStage::Complete||State.Snapshot.RequestedRunning))return TEXT("전체 정지가 확인된 뒤 새 장입이 가능합니다.");
 const auto& P=State.Snapshot;
 const double Age=FPlatformTime::Seconds()-P.PublishedWallSeconds;
 if(P.Validity!=EPlantValueValidity::Valid||Age<0||Age>2||!P.Error.IsEmpty())return TEXT("최신 설비 상태를 확인하세요.");
 return FString();
}
FString UProcessControlService::NewChargeReason() const
{
 const FString Block=ParticleChargeReason();if(!Block.IsEmpty())return Block;
 if(RecipeRevision<=0)return TEXT("먼저 입자 설정을 포함한 레시피를 적용하세요.");
 return FString();
}
bool UProcessControlService::LoadNewCharge(FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 Reason=NewChargeReason();if(!Reason.IsEmpty())return false;
 auto* Actor=Source.Get();
 Actor->ResetSimulation();Reason=Actor->Error;return Reason.IsEmpty();
}
