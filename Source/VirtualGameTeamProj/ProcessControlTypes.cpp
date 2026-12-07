#include "ProcessControlTypes.h"
#include "ProcessPlantBinding.h"
#include "ProcessDisplay.h"

int32 PlantControl::PressureTarget(const FString& Id)
{
    if(ProcessPlantBinding::SupplierIndex(Id)!=INDEX_NONE)return 0;
    if(Id==TEXT("weigher"))return 1;
    if(Id==TEXT("receiver"))return 2;
    return INDEX_NONE;
}
namespace
{
FString PurgeStopGuidance(const FPlantSimulationSnapshot& S)
{
    for(int32 I=0;I<6;++I){
        const auto& P=PlantPurgeFor(S,I);
        if(!P.RequestedEnabled&&!P.AppliedEnabled)continue;
        const FString Name=FString::Printf(TEXT("공급 %c 연결부 공기"),TCHAR('A'+I));
        if(P.RequestedEnabled)return Name+TEXT("를 정지하세요.");
        return Name+TEXT(" 정지 요청됨 · 실제 공기 차단을 기다리세요.");
    }
    return {};
}

FString AwaitValveEnd(const TCHAR* Name,const FPlantValveActuatorSnapshot& Valve,bool Opening)
{
    const bool Moving=Opening?Valve.AngularSpeedDegrees>0:Valve.AngularSpeedDegrees<0;
    FString State=Moving?(Opening?TEXT("여는 중"):TEXT("닫는 중")):(Opening?TEXT("열기 요청됨"):TEXT("닫기 요청됨"));
    if(Moving&&FMath::IsFinite(Valve.AngleDegrees))State+=TEXT(" · ")+ProcessDisplay::Number(Valve.AngleDegrees)+TEXT("°");
    return FString(Name)+TEXT(" ")+State+(Opening?TEXT(" · 열림 확인을 기다리세요."):TEXT(" · 닫힘 확인을 기다리세요."));
}
}

FString PlantControl::ReceiverAirStartReason(const FPlantSimulationSnapshot& S)
{
    if(!S.ReceiverAssistFitted||!S.AppliedPressureValid)return TEXT("수취부 배출 공압의 적용 상태를 확인하세요.");
    if(!S.RequestedRunning||S.Execution!=EPlantExecutionState::Running)return TEXT("수동 운전을 시작한 뒤 분사할 수 있습니다.");
    if(S.RequestedGaugePressurePa.Z!=0)return TEXT("수취호퍼 흡입 압력을 0 kPa(g)로 적용하세요.");
    if(S.AppliedGaugePressurePa.Z!=0||S.ReceiverVacuumActive||!S.ReceiverVacuumIsolated)
        return TEXT("0 kPa(g) 요청됨 · 실제 압력과 상부 진공관 차단을 기다리세요.");
    const int32 WH=S.RequestedSuppliers.Num(), RH=WH+1;
    if(!S.ValveActuators.IsValidIndex(RH))return TEXT("수취 출구 BV272 위치 미확인 · 작업자 응답을 기다리세요.");
    const auto& Outlet=S.ValveActuators[RH];
    if(Outlet.Tripped)return TEXT("수취 출구 BV272 과부하 정지 · 구동기 상태를 확인하세요.");
    if(!Outlet.Open||!S.RequestedReceiverOpen||!S.AppliedReceiverOpen){
        if(!S.RequestedReceiverOpen){
            // An active connector purge also blocks opening BV272 itself.
            const FString Purge=PurgeStopGuidance(S);
            if(!Purge.IsEmpty())return Purge;
            return TEXT("수취 출구 BV272를 여세요.");
        }
        return AwaitValveEnd(TEXT("BV272"),Outlet,true);
    }
    const auto& VT=S.ValveActuators[WH];
    if(VT.Tripped)return TEXT("WH-101 출구 VT 과부하 정지 · 구동기 상태를 확인하세요.");
    if(!VT.Closed||S.RequestedHopperOpen||S.AppliedHopperOpen){
        if(S.RequestedHopperOpen)return TEXT("WH-101 출구 VT를 닫으세요.");
        if(S.ClosureGuardMask&(1u<<WH))return TEXT("WH-101 출구 VT 닫힘 보호 중 · 개구의 입자가 빠져나가기를 기다리세요.");
        return AwaitValveEnd(TEXT("WH-101 출구 VT"),VT,false);
    }
    return PurgeStopGuidance(S);
}
bool PlantControl::SamePressureTarget(const FString& A,const FString& B)
{
    return A==B&&PressureTarget(A)!=INDEX_NONE;
}

namespace
{
bool IsSupplier(const FString& Id) { return ProcessPlantBinding::SupplierIndex(Id) != INDEX_NONE; }
bool IsValve(const FString& Id) { return IsSupplier(Id) || ProcessPlantBinding::InletIndex(Id)!=INDEX_NONE || Id == TEXT("weigher") || Id == TEXT("receiver"); }
int32 ValveIndex(const FPlantSimulationSnapshot& State, const FString& Id)
{
    const int32 Inlet=ProcessPlantBinding::InletIndex(Id);
    if(Inlet!=INDEX_NONE)return State.RequestedSuppliers.Num()+2+Inlet;
    if (Id == TEXT("weigher")) return State.RequestedSuppliers.Num();
    if (Id == TEXT("receiver")) return State.RequestedSuppliers.Num() + 1;
    return ProcessPlantBinding::SupplierIndex(Id);
}
bool OppositeValveRequest(const FProcessCommandRecord& Pending, const FString& Id, double Value)
{
    return Pending.IsPending() && !Pending.UsesStopSequence && Pending.Command == EProcessCommand::Valve &&
        Pending.EquipmentId == Id && Pending.Value != Value;
}
bool IsSafety(EProcessCommand C, double V) { return C == EProcessCommand::StopAll || ((C == EProcessCommand::Valve || C == EProcessCommand::MixerEnabled || C == EProcessCommand::PurgeEnabled || C == EProcessCommand::ReceiverDischargeAir) && V == 0); }
}

void FProcessControlMachine::InvalidatePending(const FString& Reason, EProcessCommandStatus Status)
{
    for (auto& Pair : History) if (Pair.Value.IsPending()) { Pair.Value.Status = Status; Pair.Value.Message = Reason; }
}

void FProcessControlMachine::Connect(const FPlantSimulationSnapshot& State)
{
    InvalidatePending(TEXT("연결이 변경되었습니다. 이전 요청 결과는 미확인입니다."), EProcessCommandStatus::Unknown);
    ++Connection; Snapshot = State; Connected = true; ManualGranted = false;
    StopStage = EProcessStopStage::None; StopRequest.Invalidate();
    FreezeState = EProcessFreezeState::None; StopFailureEquipment.Empty(); StopFailureReason.Empty();
}

void FProcessControlMachine::Disconnect(const FString& Reason)
{
    InvalidatePending(Reason, EProcessCommandStatus::Unknown);
    if (IsStopping()) StopStage = EProcessStopStage::Failed;
    if (FreezeState != EProcessFreezeState::None)
        SetFreezeResult(EProcessFreezeState::Unconfirmed, TEXT("연결 해제 · 현재 계산 동결 여부 미확인"));
    Connected = false; ManualGranted = false;
}

bool FProcessControlMachine::Fresh(double Now) const
{
    return Connected && Snapshot.Validity == EPlantValueValidity::Valid && Snapshot.PublishedWallSeconds > 0 &&
        Now >= Snapshot.PublishedWallSeconds && Now - Snapshot.PublishedWallSeconds <= 2.0;
}

bool FProcessControlMachine::UsesStopSequence(EProcessCommand C, double V) const
{
    return C == EProcessCommand::StopAll || (C == EProcessCommand::Pause && PausePolicy == EProcessPausePolicy::CloseThenPause) ||
        (C!=EProcessCommand::ReceiverDischargeAir && IsSafety(C,V) && Snapshot.Execution == EPlantExecutionState::Paused && PausedClosePolicy == EProcessPausedClosePolicy::StopAll);
}

const FProcessCommandRecord* FProcessControlMachine::LatestManualPressure(const FString& Equipment) const
{
    const auto* Stop=History.Find(StopRequest);
    const FProcessCommandRecord* Latest=nullptr;
    for(const auto& Pair:History){
        const auto& R=Pair.Value;
        if(R.Command==EProcessCommand::Pressure&&R.EquipmentId==Equipment&&R.Connection==Connection&&
           R.Epoch==Snapshot.Epoch&&!R.AutomaticPressure&&(!Stop||R.AcceptedAt>=Stop->AcceptedAt)&&
           (!Latest||R.AcceptedAt>Latest->AcceptedAt))Latest=&R;
    }
    return Latest;
}

FString FProcessControlMachine::UnavailableReason(const FString& Id, EProcessCommand C, double V, double Now) const
{
    if(C==EProcessCommand::RecoverBatch&&(!AutomationDispatch||Id!=TEXT("plant")))return TEXT("명시적인 배치 재개에서만 복구 검증할 수 있습니다.");
    if(AutomationActive&&!AutomationDispatch&&C!=EProcessCommand::StopAll&&C!=EProcessCommand::Pause)return TEXT("자동 배치 실행 중입니다. 수동 조치가 필요하면 전체 정지를 선택하세요.");
    if((C==EProcessCommand::BeginB||C==EProcessCommand::CombineAB||C==EProcessCommand::BeginAdditive)&&(!AutomationDispatch||Id!=TEXT("plant")||!Snapshot.SupplyABatch.Supported))return TEXT("자동 순차 배치에서만 원료를 전환·합산할 수 있습니다.");
    if(C==EProcessCommand::FinalizeADose&&(!AutomationDispatch||(ProcessPlantBinding::SupplierIndex(Id)<0)||!Snapshot.SupplyABatch.Supported))return TEXT("자동 계량에서만 최종 배치를 확정할 수 있습니다.");
    if(C==EProcessCommand::CaptureABatch&&(!AutomationDispatch||ProcessPlantBinding::SupplierIndex(Id)<0||!Snapshot.SupplyABatch.Supported))return TEXT("자동 시작에서만 A 초기 배치를 확정할 수 있습니다.");
    if (!FMath::IsFinite(V)) return TEXT("유한한 숫자를 입력하세요.");
    if ((C == EProcessCommand::Valve && !IsValve(Id)) ||
        ((C == EProcessCommand::MixerEnabled || C == EProcessCommand::MixerRPM) && Id != TEXT("mixer")) ||
        ((C == EProcessCommand::StopAll || C == EProcessCommand::Resume || C == EProcessCommand::Pause) && Id != TEXT("plant")))
        return TEXT("이 장비에서 지원하지 않는 명령입니다.");
    if(C==EProcessCommand::ReceiverDischargeAir){
        if(Id!=TEXT("receiver")||!Snapshot.ReceiverAssistFitted||(V!=0&&V!=1))return TEXT("수취부의 배출 공압 시작·정지만 지원합니다.");
        if(V!=0){auto Reason=PlantControl::ReceiverAirStartReason(Snapshot);if(!Reason.IsEmpty())return Reason;}
    }
    if(C==EProcessCommand::Valve&&ProcessPlantBinding::InletIndex(Id)!=INDEX_NONE&&!Snapshot.HasInlet(ProcessPlantBinding::InletIndex(Id)))
        return TEXT("이 해석 데이터에는 선택한 입구 구동기가 없습니다.");
    if(C==EProcessCommand::Valve&&V==1&&Id==TEXT("weigher")&&Snapshot.ReceiverInletUnrated)
        return TEXT("BV122 구동 사양 설정 후 WH-101 출구를 여세요.");
    if(C==EProcessCommand::PurgePressure||C==EProcessCommand::PurgeEnabled)
    {
        if(ProcessPlantBinding::SupplierIndex(Id)<0)return TEXT("공급호퍼를 선택하세요.");
        const auto& Purge=PlantPurgeFor(Snapshot,ProcessPlantBinding::SupplierIndex(Id));
        if(!Purge.Supported)return TEXT("이 장비·해석 구성은 선택한 연결부 공기를 지원하지 않습니다.");
        if(!Purge.Valid)return TEXT("선택 공급 연결부의 최신 작업자 상태 확인 필요");
        if(C==EProcessCommand::PurgePressure&&(V<0||V>1000))return TEXT("연결부 공기 모델 시험 범위는 0~1 kPa(g)입니다. 범위 밖 값은 거부합니다.");
        if(C==EProcessCommand::PurgeEnabled&&V!=0&&V!=1)return TEXT("공기 시작/정지 값은 1 또는 0이어야 합니다.");
        const bool Want=C==EProcessCommand::PurgePressure?Purge.RequestedEnabled:V==1;
        if(Want&&Snapshot.InletCount&&!Snapshot.IsInletOpen(ProcessPlantBinding::SupplierIndex(Id)))
            return TEXT("선택한 WH-101 입구의 열림 끝 위치를 확인한 뒤 연결부 공기를 시작하세요.");
        const double Pa=C==EProcessCommand::PurgePressure?V:Purge.RequestedGaugePa;
        bool SupplierRequested=false;for(bool Open:Snapshot.RequestedSuppliers)SupplierRequested|=Open;
        if(Want&&(!Purge.Valid||SupplierRequested||Snapshot.AppliedSupplierMask||Snapshot.RequestedHopperOpen||Snapshot.AppliedHopperOpen||Pa<=Snapshot.RequestedGaugePressurePa.Y))
            return TEXT("공급 밸브·칭량 출구의 실제 닫힘과 칭량보다 높은 연결부 공기 압력을 확인하세요.");
    }
    if(C==EProcessCommand::Valve&&V==1&&(Id!=TEXT("weigher")||!AutomationDispatch)&&(AnyPlantPurge(Snapshot,[](const auto& P){return P.RequestedEnabled||P.AppliedEnabled;})))
        return Id==TEXT("weigher")?PurgeStopGuidance(Snapshot):FString(TEXT("연결부 공기 정지 확인 후 다른 밸브를 여세요."));
    if(C==EProcessCommand::Pressure&&Id==TEXT("weigher")&&(AnyPlantPurge(Snapshot,[V](const auto& P){return P.RequestedEnabled&&V>=P.RequestedGaugePa;})))
        return TEXT("연결부 공기 압력이 칭량 압력보다 높아야 합니다. 공기 정지 후 변경하세요.");
    if(C == EProcessCommand::Valve && IsSupplier(Id) && !Snapshot.RequestedSuppliers.IsValidIndex(ProcessPlantBinding::SupplierIndex(Id)))
        return TEXT("이 해석 구성에서는 시뮬레이션 미구현입니다.");
    if(C==EProcessCommand::Pressure)
    {
        const int32 Target=PlantControl::PressureTarget(Id);
        if(Target==INDEX_NONE||!Snapshot.PressureControlEnabled||
            (IsSupplier(Id)&&!Snapshot.RequestedSuppliers.IsValidIndex(ProcessPlantBinding::SupplierIndex(Id))))
            return TEXT("이 장비·해석 구성은 압력 설정을 지원하지 않습니다.");
        if(V<PlantControl::MinGaugePa||V>(Target==2?0:PlantControl::MaxGaugePa))
            return TEXT("압력 범위: 각 공급호퍼·칭량 -1~+1, 수취 -1~0 kPa(g). 범위 밖 값은 거부합니다.");
        if(Target==2&&V!=0&&(Snapshot.RequestedReceiverOpen||Snapshot.AppliedReceiverOpen))
            return TEXT("수취 출구가 열려 있으면 대기압 0으로 배기됩니다. 출구 닫힘 확인 후 흡입 압력을 요청하세요.");
    }
    if ((C == EProcessCommand::Valve || C == EProcessCommand::MixerEnabled) && V != 0 && V != 1)
        return TEXT("열림/닫힘 또는 시작/정지 값만 사용할 수 있습니다.");
    if (C == EProcessCommand::MixerRPM && (V < PlantControl::MinRPM || V > PlantControl::MaxRPM))
        return TEXT("목표 회전속도는 0~30 rpm입니다. 범위를 벗어난 값은 적용하지 않습니다.");
    if (!Connected) return TEXT("시뮬레이션에 연결되지 않았습니다.");
    if (Snapshot.Validity == EPlantValueValidity::Error || Snapshot.Execution == EPlantExecutionState::Fault)
        return TEXT("계산 오류입니다. 복구·초기화 후 다시 연결해야 합니다.");
    if (!Fresh(Now)) return TEXT("상태가 오래되었거나 준비 중입니다. 최신 확인값을 기다리세요.");
    if (!ProcessPlantBinding::SupportedCount(Snapshot.RequestedSuppliers.Num())) return TEXT("검증되지 않은 공급기 구성입니다.");
    if (UsesStopSequence(C,V))
    {
        if(!FMath::IsFinite(StopTimeoutSeconds)||StopTimeoutSeconds<=0)return TEXT("전체 정지 제한 시간은 유한한 양수여야 합니다.");
        if(!FMath::IsFinite(CommandTimeoutSeconds)||CommandTimeoutSeconds<=0)return TEXT("작업자 응답 제한 시간은 유한한 양수여야 합니다.");
        if (TimeoutPolicy == EProcessTimeoutPolicy::Unspecified) return TEXT("닫힘 실패 시 계산 처리 정책을 먼저 설정해야 합니다.");
    }
    if (C == EProcessCommand::StopAll) return IsStopping() ? TEXT("전체 정지를 확인하고 있습니다.") : FString();
    if (IsStopping() && (C==EProcessCommand::Valve||!IsSafety(C,V))) return TEXT("전체 정지 확인 중입니다. 장비의 정지 응답을 기다리세요.");
    if (IsSafety(C,V))
    {
        FProcessCommandRecord Test; Test.Command=C; Test.EquipmentId=Id; Test.Value=V;
        if (Snapshot.Execution == EPlantExecutionState::Paused && !Matches(Test))
        {
            if (PausedClosePolicy != EProcessPausedClosePolicy::StopAll)
                return TEXT("계산 일시정지 중에는 닫힘을 처리할 수 없습니다. 전체 정지를 선택하세요.");
            if (TimeoutPolicy == EProcessTimeoutPolicy::Unspecified) return TEXT("정지 실패 정책 설정이 필요합니다.");
        }
        return FString(); // Closing/stop never waits behind another device command.
    }
    if (!ManualGranted && InStartupStandby() && C!=EProcessCommand::Resume)
        return TEXT("설정 대기 중입니다. 수동 운전 시작 후 장비를 조작하세요.");
    if (!ManualGranted && !(C==EProcessCommand::Resume && InStartupStandby())) return TEXT("먼저 ‘수동 조작 · 전체 정지’를 선택해 정지 완료를 확인하세요.");
    // Manual pause has the same priority as full stop, including over pending openings/RPM changes.
    if (C == EProcessCommand::Pause && UsesStopSequence(C,V)) return FString();
    if(!FMath::IsFinite(CommandTimeoutSeconds)||CommandTimeoutSeconds<=0)return TEXT("명령 제한 시간은 유한한 양수여야 합니다.");
    if(AutomationDispatch&&C==EProcessCommand::Valve&&Id==TEXT("weigher")&&V==1&&Snapshot.FeedPreparation.Enabled&&
        (!FMath::IsFinite(TransferPreparationTimeoutSeconds)||TransferPreparationTimeoutSeconds<=0))
        return TEXT("공급 준비 제한 시간은 유한한 양수여야 합니다.");
    if (C == EProcessCommand::Pause && PausePolicy == EProcessPausePolicy::Unspecified) return TEXT("계산 일시정지 정책 설정이 필요합니다.");
    if (C == EProcessCommand::Resume && Snapshot.Execution != EPlantExecutionState::Paused && Snapshot.Execution != EPlantExecutionState::Running)
        return TEXT("계산 실행 상태 확인을 기다리세요.");
    if ((C == EProcessCommand::Valve || C == EProcessCommand::MixerEnabled || C==EProcessCommand::Pressure || C==EProcessCommand::PurgePressure || C==EProcessCommand::PurgeEnabled) &&
        (Snapshot.Execution != EPlantExecutionState::Running || !Snapshot.RequestedRunning))
        return C==EProcessCommand::Pressure && Snapshot.Execution==EPlantExecutionState::Paused?
            TEXT("계산이 일시정지돼 있습니다. 계산만 재개한 뒤 압력 적용을 누르세요."):
            TEXT("계산이 일시정지 중입니다. ‘수동 운전 시작 · 계산 재개’를 먼저 누르세요.");
    // Equipment-only commissioning can exercise the VT stroke without an inventory batch.
    const int32 VT=Snapshot.RequestedSuppliers.Num();
    const bool DryVTPressure=!AutomationActive&&C==EProcessCommand::Pressure&&Id==TEXT("weigher")&&
        Snapshot.EquipmentOnly&&Snapshot.IsInletOpen(6)&&Snapshot.RequestedHopperOpen&&Snapshot.AppliedHopperOpen&&
        !Snapshot.RequestedReceiverOpen&&!Snapshot.AppliedReceiverOpen&&!Snapshot.AppliedSupplierMask&&!Snapshot.RequestedSuppliers.Contains(true)&&
        !Snapshot.ValveActuators.ContainsByPredicate([](const auto& Valve){return Valve.Tripped;})&&
        Snapshot.ValveActuators.IsValidIndex(VT)&&Snapshot.ValveActuators[VT].AngleDegrees>0&&Snapshot.ValveActuators[VT].AngularSpeedDegrees>=0;
    for (const auto& Pair : History)
    {
        if(DryVTPressure&&Pair.Value.Command==EProcessCommand::Valve&&Pair.Value.EquipmentId==Id&&Pair.Value.Value==1&&
            Pair.Value.Epoch==Snapshot.Epoch&&Pair.Value.Connection==Connection&&Pair.Value.Revision>0&&
            Pair.Value.Revision==Snapshot.Transfer.OpeningControlRevision)continue;
        if (!AutomationDispatch && C == EProcessCommand::Valve && OppositeValveRequest(Pair.Value,Id,V) &&
            Snapshot.ValveActuators.IsValidIndex(ValveIndex(Snapshot,Id))) continue;
        if(StagePressureDispatch&&C==EProcessCommand::Pressure&&Pair.Key==ConcurrentPressureOpening&&
            Pair.Value.Command==EProcessCommand::Valve&&Pair.Value.Value==1)continue;
        const auto Other=Pair.Value.Command;
        const bool IndependentMaterialCommand=DispatchMixRun>0&&(Other==EProcessCommand::CaptureABatch||
            Other==EProcessCommand::BeginB||Other==EProcessCommand::CombineAB||Other==EProcessCommand::BeginAdditive);
        if (Pair.Value.IsPending() && (Pair.Value.EquipmentId == Id || (Pair.Value.EquipmentId == TEXT("plant") && !IndependentMaterialCommand) ||
            (C==EProcessCommand::Pressure && Pair.Value.Command==C && PlantControl::SamePressureTarget(Pair.Value.EquipmentId,Id))))
            return TEXT("이 장비의 이전 요청을 확인 중입니다. 닫기·전체 정지는 사용할 수 있습니다.");
    }
    return FString();
}

bool FProcessControlMachine::Matches(const FProcessCommandRecord& R) const
{
    if(R.Command==EProcessCommand::ReceiverDischargeAir)
        return Snapshot.ReceiverAssistFitted&&Snapshot.RequestedReceiverDischargeAir==(R.Value!=0)&&
            (R.Value!=0?Snapshot.ReceiverDischargeFlowM3s>0:Snapshot.ReceiverDischargeFlowM3s==0);
    if(R.Command==EProcessCommand::RecoverBatch)return R.Revision>0&&Snapshot.Recovery.Ticket==R.Revision&&Snapshot.Recovery.AcceptedRevision==R.Revision&&Snapshot.Recovery.RequestId==R.RequestId&&Snapshot.Recovery.Valid&&Snapshot.Recovery.ForeignIds.IsEmpty();
    if(R.Command==EProcessCommand::BeginB||R.Command==EProcessCommand::CombineAB||R.Command==EProcessCommand::BeginAdditive)return R.Revision>0&&Snapshot.SupplyABatch.Valid&&Snapshot.SequentialBatch.TransitionRevision==R.Revision&&Snapshot.SupplyABatch.CaptureRevision==R.Revision;
    if(R.Command==EProcessCommand::FinalizeADose)return R.Revision>0&&Snapshot.SupplyABatch.Valid&&Snapshot.SupplyABatch.DoseFinalized&&Snapshot.SupplyABatch.DoseFinalizeRevision==R.Revision;
    if(R.Command==EProcessCommand::CaptureABatch)return R.Revision>0&&Snapshot.SupplyABatch.Valid&&Snapshot.SupplyABatch.CaptureRevision==R.Revision;
    if(R.Command==EProcessCommand::PurgePressure||R.Command==EProcessCommand::PurgeEnabled)
    {
        const auto& P=PlantPurgeFor(Snapshot,ProcessPlantBinding::SupplierIndex(R.EquipmentId));
        if(!P.Supported||!P.Valid||P.AppliedRevision<R.Revision||(R.Revision>0&&P.CancelledRevision>=R.Revision))return false;
        if(R.Command==EProcessCommand::PurgePressure)return P.RequestedGaugePa==R.Value&&P.AppliedGaugePa==R.Value;
        if(R.Value==0)return !P.RequestedEnabled&&!P.AppliedEnabled&&P.RequestedGaugePa==0&&P.AppliedGaugePa==0&&P.FlowM3s==0;
        return P.RequestedEnabled&&P.AppliedEnabled&&P.FlowM3s>0&&P.RequestedGaugePa==P.AppliedGaugePa;
    }
    if(R.Command==EProcessCommand::Pressure)
    {
        if(R.PressureStage.IsValid()&&Snapshot.ScopedPressureAppliedRevision!=R.Revision)return false;
        const int32 Target=PlantControl::PressureTarget(R.EquipmentId);
        if(Target==0&&R.IndividualPressure){
            const int32 Source=ProcessPlantBinding::SupplierIndex(R.EquipmentId);
            return Snapshot.AppliedPressureValid&&Snapshot.PressureAppliedRevision>=R.Revision&&
                Snapshot.SupplierPressure(Source,false)==R.Value&&PlantControl::AppliedPressureMatches(Snapshot.SupplierPressure(Source,true),R.Value);
        }
        if(Target==0)for(int I=0;I<Snapshot.AppliedSupplierPa.Num();++I)
            if(!PlantControl::AppliedPressureMatches(Snapshot.SupplierPressure(I,true),R.Value)||Snapshot.SupplierPressure(I,false)!=R.Value)return false;
        return Target!=INDEX_NONE&&Snapshot.PressureControlEnabled&&Snapshot.AppliedPressureValid&&
            Snapshot.PressureAppliedRevision>=R.Revision&&Snapshot.RequestedGaugePressurePa[Target]==R.Value&&
            PlantControl::AppliedPressureMatches(Snapshot.AppliedGaugePressurePa[Target],R.Value);
    }
    if (R.Command == EProcessCommand::Valve)
    {
        const bool Want=R.Value!=0;
        const int32 VI=ValveIndex(Snapshot,R.EquipmentId);
        if(Snapshot.ValveActuators.IsValidIndex(VI)){const auto& V=Snapshot.ValveActuators[VI];if(V.Tripped)return false;
            const auto& D=Snapshot.DoseCutoff;
            const bool MeteredPass=Want&&IsSupplier(R.EquipmentId)&&D.Valid&&D.Triggered&&!D.Cancelled&&D.OpenedSeconds>=0&&D.Supplier==VI&&
                D.Epoch==R.Epoch&&D.RequestId==R.RequestId&&D.ArmRevision==R.Revision;
            const int32 InletIndex=ProcessPlantBinding::InletIndex(R.EquipmentId);
            const bool InletAtTarget=Want&&InletIndex>=0&&Snapshot.IsInletOpen(InletIndex);
            if(!(Want?V.Open:V.Closed)&&!MeteredPass&&!InletAtTarget)return false;}
        if (IsSupplier(R.EquipmentId))
        {
            const int32 I=R.EquipmentId[7]-TCHAR('a');
            const auto& D=Snapshot.DoseCutoff;
            // An autonomous dose may already have closed before the next slow UI frame.
            // Only this exact acknowledged opening token proves that its open command ran.
            if(Want&&R.Revision>0&&D.Valid&&!D.Cancelled&&D.RequestId==R.RequestId&&D.Epoch==R.Epoch&&
               D.ArmRevision==R.Revision&&D.Supplier==I&&D.OpenedSeconds>=0)return true;
            const auto& B=PlantBrakeFor(Snapshot,I);
            if(B.Supported&&(!B.Valid||(Want?(B.Required||B.Applied):(B.Required&&!B.Applied))))return false;
            return Snapshot.RequestedSuppliers.IsValidIndex(I) && Snapshot.RequestedSuppliers[I]==Want &&
                ((Snapshot.AppliedSupplierMask & (1<<I))!=0)==Want;
        }
        const int32 Inlet=ProcessPlantBinding::InletIndex(R.EquipmentId);
        if(Inlet!=INDEX_NONE)return Snapshot.HasInlet(Inlet)&&bool(Snapshot.RequestedInlets&(1u<<Inlet))==Want;
        if (R.EquipmentId==TEXT("weigher")) return Snapshot.RequestedHopperOpen==Want && Snapshot.AppliedHopperOpen==Want &&
            (!R.PreparedOpening||R.Revision==0||(Snapshot.FeedPreparation.RequestRevision==R.Revision&&Snapshot.FeedPreparation.State==EPlantFeedPreparationState::Opened));
        if (R.EquipmentId==TEXT("receiver")) return Snapshot.RequestedReceiverOpen==Want && Snapshot.AppliedReceiverOpen==Want;
    }
    if(R.SpeedRun>0)return R.Revision>0&&Snapshot.MixRun==R.SpeedRun&&Snapshot.SpeedAppliedRevision==R.Revision&&
        Snapshot.WorkerMixerEnabled&&Snapshot.AppliedRPMValid&&Snapshot.MixerTargetApplied(R.Value);
    if (R.Command==EProcessCommand::MixerRPM)
        return Snapshot.WorkerTargetRPM==R.Value && Snapshot.RequestedRPM==R.Value &&
            (!Snapshot.WorkerMixerEnabled || (Snapshot.AppliedRPMValid && Snapshot.MixerTargetApplied(R.Value)));
    if (R.Command==EProcessCommand::MixerEnabled)
        return Snapshot.RequestedMixerEnabled==(R.Value!=0) && Snapshot.WorkerMixerEnabled==(R.Value!=0) && Snapshot.AppliedRPMValid &&
            Snapshot.MixerTargetApplied(R.Value!=0?Snapshot.WorkerTargetRPM:0);
    if (R.Command==EProcessCommand::Resume) return Snapshot.Execution==EPlantExecutionState::Running && Snapshot.RequestedRunning;
    if (R.Command==EProcessCommand::Pause) return Snapshot.Execution==EPlantExecutionState::Paused && !Snapshot.RequestedRunning;
    return false;
}

bool FProcessControlMachine::AllClosed() const
{
    if(Snapshot.RequestedReceiverDischargeAir||Snapshot.ReceiverDischargeFlowM3s!=0)return false;
    if(Snapshot.RequestedInlets||((Snapshot.InletCount||!Snapshot.ValveActuators.IsEmpty())&&Snapshot.ValveActuators.Num()!=Snapshot.ExpectedValveCount()))return false;
    for(const auto& V:Snapshot.ValveActuators)if(!V.Closed||V.Tripped)return false;
    if (!ProcessPlantBinding::SupportedCount(Snapshot.RequestedSuppliers.Num()) || Snapshot.AppliedSupplierMask!=0 || Snapshot.AppliedHopperOpen || Snapshot.AppliedReceiverOpen ||
        Snapshot.RequestedHopperOpen || Snapshot.RequestedReceiverOpen || Snapshot.RequestedMixerEnabled || Snapshot.WorkerMixerEnabled ||
        !Snapshot.AppliedRPMValid || Snapshot.AppliedRPM!=0) return false;
    for (bool Open:Snapshot.RequestedSuppliers) if (Open) return false;
    for(int32 I=0;I<6;++I){const auto& B=PlantBrakeFor(Snapshot,I);if(B.Supported&&(!B.Valid||(B.Required&&!B.Applied)))return false;}
    if(Snapshot.PressureControlEnabled&&(!Snapshot.SuppliersVented()||!Snapshot.AppliedPressureValid||
        Snapshot.RequestedGaugePressurePa!=FVector::ZeroVector||Snapshot.AppliedGaugePressurePa!=FVector::ZeroVector))return false;
    for(int32 I=0;I<6;++I){const auto& P=PlantPurgeFor(Snapshot,I);if(P.Supported&&(!P.Valid||P.RequestedEnabled||P.AppliedEnabled||P.RequestedGaugePa!=0||P.AppliedGaugePa!=0||P.FlowM3s!=0))return false;}
    return true;
}

FProcessCommandRecord FProcessControlMachine::Submit(FGuid Id, int64 Epoch, const FString& Equipment, EProcessCommand Command, double Value,
    double Now, const FProcessControlTransport& Send, const FString& AdmissionError)
{
    if (const auto* Existing=History.Find(Id))
    {
        if (Existing->Epoch==Epoch && Existing->Connection==Connection && Existing->EquipmentId==Equipment && Existing->Command==Command && Existing->Value==Value)
            return *Existing; // Idempotent replay, including terminal and timed-out requests.
        auto R=*Existing; R.Status=EProcessCommandStatus::Rejected; R.Message=TEXT("같은 요청 번호를 다른 내용이나 연결에서 다시 사용할 수 없습니다."); return R;
    }
    FProcessCommandRecord R;
    R.RequestId=Id; R.Epoch=Epoch; R.Connection=Connection; R.EquipmentId=Equipment; R.Command=Command; R.Value=Value;
    R.SpeedRun=DispatchMixRun;
    R.AcceptedAt=Now; R.MotionStartSeconds=Snapshot.PhysicalSeconds; R.Deadline=Now+FMath::Max(0.1,CommandTimeoutSeconds); R.BaselineSequence=Snapshot.Sequence;
    R.PreparedOpening=AutomationDispatch&&Command==EProcessCommand::Valve&&Equipment==TEXT("weigher")&&Value==1&&Snapshot.FeedPreparation.Enabled&&(!Snapshot.AppliedHopperOpen||Snapshot.ValveActuators.IsValidIndex(ValveIndex(Snapshot,Equipment)));
    if(R.PreparedOpening)R.Deadline=Now+TransferPreparationTimeoutSeconds;
    // Mechanical protected closure includes upstream isolation and gravity clearing.
    // Bound it by the existing whole-stop closure budget, not the generic 10s mailbox budget.
    // The whole-stop deadline itself is unchanged and always takes precedence.
    R.AutomaticPressure=AutomationDispatch&&Command==EProcessCommand::Pressure;
    R.IndividualPressure=Command==EProcessCommand::Pressure&&IsSupplier(Equipment);
    const bool ProtectedSupplyClose=Command==EProcessCommand::Valve&&(ProcessPlantBinding::SupplierIndex(Equipment)>=0)&&Value==0&&(PlantBrakeFor(Snapshot,ProcessPlantBinding::SupplierIndex(Equipment)).Supported);
    if(ProtectedSupplyClose&&FMath::IsFinite(StopTimeoutSeconds)&&StopTimeoutSeconds>0)R.Deadline=Now+StopTimeoutSeconds;
    FString Reason = !Id.IsValid() ? TEXT("요청 번호가 필요합니다.") : Epoch!=Snapshot.Epoch ? TEXT("초기화 세대가 변경되었습니다. 새 상태에서 다시 요청하세요.") : !AdmissionError.IsEmpty() ? AdmissionError : UnavailableReason(Equipment,Command,Value,Now);
    if (!Reason.IsEmpty()) { R.Status=EProcessCommandStatus::Rejected; R.Message=Reason; History.Add(Id,R); LastRequest=Id; return R; }
    const bool StopSequence=UsesStopSequence(Command,Value);
    if (StopSequence)
    {
        InvalidatePending(TEXT("전체 정지가 우선 처리됩니다. 이전 요청의 최종 적용 여부는 미확인입니다."),EProcessCommandStatus::Unknown);
        ManualGranted=false; StopStage=EProcessStopStage::Requested; StopRequest=Id; R.UsesStopSequence=true;
        FreezeState=EProcessFreezeState::None;StopFailureEquipment.Empty();StopFailureReason.Empty();
        StopDeadline=Now+FMath::Max(0.1,StopTimeoutSeconds); R.Deadline=StopDeadline;
    }
    if(!StopSequence&&Command==EProcessCommand::Valve){
        bool Duplicate=false;
        for(const auto& Pair:History){
            const auto& Other=Pair.Value;
            if(Other.IsPending()&&Other.Connection==Connection&&Other.Epoch==Epoch&&Other.EquipmentId==Equipment&&
                Other.Command==Command&&Other.Value==Value&&!Other.UsesStopSequence){Duplicate=true;break;}
        }
        if(Duplicate){
            R.Status=EProcessCommandStatus::Rejected;R.Message=TEXT("같은 방향의 밸브 요청 적용 확인 중");
            History.Add(Id,R);LastRequest=Id;return R;
        }
    }
    bool Reversing=false;
    if (!StopSequence && Command==EProcessCommand::Valve)
        for (const auto& Pair : History)
            if (OppositeValveRequest(Pair.Value,Equipment,Value)) { Reversing=true; break; }
    // Register this capture even if an inlet was already open; persist the worker close
    // in the actor mailbox even if the motor reached its end switch before this tick.
    const int32 Inlet=ProcessPlantBinding::InletIndex(Equipment);
    const bool AutoInlet=AutomationDispatch&&Command==EProcessCommand::Valve&&Inlet>=0&&Inlet<6&&
        (Value==0||Snapshot.InletDoseCapture!=Snapshot.SupplyABatch.CaptureRevision||Snapshot.InletDoseSupplier!=Inlet);
    const bool MailboxConfirmed=Snapshot.ProcessedControlRevision>=Snapshot.RequestedControlRevision;
    DispatchDeadline=R.Deadline;
    TGuardValue<FGuid> DispatchId(DispatchRequestId,Id);
    if (StopSequence && MailboxConfirmed && AllClosed() && Snapshot.Execution==EPlantExecutionState::Paused && !Snapshot.RequestedRunning)
    {
        StopStage=EProcessStopStage::Complete;ManualGranted=true;
        R.Status=EProcessCommandStatus::Applied;R.Message=TEXT("이미 시뮬레이션 정지 완료 · 최신 압력(지원 시)·밸브·RPM·작업자 일시정지 확인값 기준");
    }
    // An automatic timed stop needs an acknowledgement for this request even when a
    // previous whole-stop already left RPM at zero. Manual idempotent controls stay unchanged.
    else if (!StopSequence && !AutoInlet && !Reversing && !DispatchMixRun && !StagePressureDispatch && !(AutomationDispatch&&Command==EProcessCommand::MixerEnabled&&Value==0) && MailboxConfirmed && Matches(R))
    {
        R.Status=EProcessCommandStatus::Applied;
        R.Message=Command==EProcessCommand::Valve ? (Value==0?TEXT("이미 닫힘 · 최신 적용값 확인"):TEXT("이미 열림 · 최신 적용값 확인")) : TEXT("이미 요청한 상태입니다 · 최신 확인값 기준");
    }
    else if (!Send(StopSequence?EProcessCommand::StopAll:Command,Equipment,Value,Epoch,R.Revision,Reason))
    {
        R.Status=EProcessCommandStatus::Failed; R.Message=Reason;
        if(StopSequence)StopStage=EProcessStopStage::Failed;
    }
    else
    {
        if(Command==EProcessCommand::Resume && InStartupStandby())ManualGranted=true;
        R.Status=EProcessCommandStatus::Processing;
        R.Message=StopSequence?TEXT("정지 요청 중 · 닫힘 처리를 위해 계산을 유지/재개한 뒤 다시 일시정지합니다."):TEXT("접수됨 · 작업자 적용 확인 중");
        if(StopSequence)StopRevision=R.Revision;
    }
    // An opposite command must reach the worker even if the last snapshot still shows its endpoint.
    // Retire the old request only once its replacement was accepted.
    if (!StopSequence && (R.IsPending() || R.Status==EProcessCommandStatus::Applied) && (Reversing || IsSafety(Command,Value)))
    {
        for (auto& Pair : History)
        {
            auto& Old=Pair.Value;
            if (!Old.IsPending() || Old.UsesStopSequence || Old.EquipmentId!=Equipment) continue;
            if (Command==EProcessCommand::Valve && OppositeValveRequest(Old,Equipment,Value))
                Old.Message=TEXT("반대 방향 명령을 접수하여 이전 밸브 이동을 중단했습니다.");
            else if (IsSafety(Command,Value) && (Command!=EProcessCommand::ReceiverDischargeAir||Old.Command==Command))
                Old.Message=TEXT("닫기·정지 요청이 우선 처리되어 이전 요청 결과는 미확인입니다.");
            else continue;
            Old.Status=EProcessCommandStatus::Unknown;
        }
    }
    History.Add(Id,R);LastRequest=Id;return R;
}

void FProcessControlMachine::FailStop(const FString& Reason, double Now, const FProcessControlTransport& Send)
{
    StopStage=EProcessStopStage::Failed; ManualGranted=false;
    StopFailureReason=Reason;StopFailureEquipment=UnconfirmedEquipment();
    SetFreezeResult(EProcessFreezeState::None, TEXT("전체 정지 다시 시도로 닫힘 확인을 재시도하세요."));
    if(TimeoutPolicy==EProcessTimeoutPolicy::Freeze)
    {
        FreezeBaselineSequence=Snapshot.Sequence;FreezeDeadline=Now+CommandTimeoutSeconds;
        FString Error;
        if(Fresh(Now) && Send(EProcessCommand::Pause,TEXT("plant"),0,Snapshot.Epoch,FreezeRevision,Error))
            SetFreezeResult(EProcessFreezeState::Awaiting, TEXT("계산 동결 요청 · 작업자 일시정지 응답 확인 중"));
        else SetFreezeResult(EProcessFreezeState::Unconfirmed, TEXT("계산 동결 요청 실패 · 동결 미확인: ")+Error);
    }
}

void FProcessControlMachine::SetFreezeResult(EProcessFreezeState Result, const FString& Message)
{
    FreezeState=Result;
    if(auto* R=History.Find(StopRequest))
    {R->Status=EProcessCommandStatus::Failed;R->Message=StopFailureReason+TEXT(" 정지 실패 · 미확인: ")+StopFailureEquipment+TEXT(" · ")+Message;}
}

void FProcessControlMachine::Observe(const FPlantSimulationSnapshot& State, double Now, const FProcessControlTransport& Send)
{
    if(!Connected)return;
    if(State.Epoch!=Snapshot.Epoch){Connect(State);return;}
    if(State.Sequence<Snapshot.Sequence)return;
    Snapshot=State;
    if(!Fresh(Now))
    {
        const bool Error=State.Validity==EPlantValueValidity::Error || State.Execution==EPlantExecutionState::Fault;
        InvalidatePending(Error?TEXT("작업자 오류 · 복구·초기화가 필요합니다."):TEXT("새 상태를 확인할 수 없습니다. 요청 결과 미확인입니다."),Error?EProcessCommandStatus::Failed:EProcessCommandStatus::Unknown);
        if(IsStopping())
        {
            StopStage=EProcessStopStage::Failed;
            StopFailureReason=Error?TEXT("작업자 오류로 전체 정지를 확인할 수 없습니다."):TEXT("상태가 만료되어 전체 정지를 확인할 수 없습니다.");
            StopFailureEquipment=UnconfirmedEquipment();
            if(TimeoutPolicy==EProcessTimeoutPolicy::Freeze)FreezeState=EProcessFreezeState::Unconfirmed;
        }
        if(FreezeState!=EProcessFreezeState::None)
            SetFreezeResult(EProcessFreezeState::Unconfirmed, Error?TEXT("작업자 오류 · 동결 미확인 · 복구·초기화 필요"):TEXT("상태 만료 · 현재 계산 동결 여부 미확인"));
        ManualGranted=false;return;
    }
    if(FreezeState==EProcessFreezeState::Awaiting)
    {
        // A successful send or an old paused snapshot is not a worker acknowledgement.
        if(State.Sequence>FreezeBaselineSequence && State.ProcessedControlRevision>=FreezeRevision &&
            State.Execution==EPlantExecutionState::Paused && !State.RequestedRunning)
            SetFreezeResult(EProcessFreezeState::Confirmed, TEXT("계산 동결 확인 · 작업자 일시정지 응답 수신 · 전체 정지 다시 시도 필요"));
        else if(Now>=FreezeDeadline)
            SetFreezeResult(EProcessFreezeState::Unconfirmed, TEXT("작업자 일시정지 응답 시간 초과 · 계산 동결 미확인 · 복구 또는 전체 정지 재시도 필요"));
    }
    if(IsStopping())
    {
        if(auto* R=History.Find(StopRequest);R&&(!State.ValveActuators.IsEmpty()||State.MixerDrive.Supported)&&State.PhysicalSeconds-R->MotionStartSeconds<60&&State.Execution==EPlantExecutionState::Running){StopDeadline=Now+StopTimeoutSeconds;R->Deadline=StopDeadline;}
        if(Now>=StopDeadline){
            if(auto* R=History.Find(StopRequest))R->TimedOut=true;
            FailStop(TEXT("전체 정지 제한 시간을 초과했습니다."),Now,Send);
        }
        else if(StopStage==EProcessStopStage::Requested || StopStage==EProcessStopStage::Closing)
        {
            StopStage=EProcessStopStage::Closing;
            auto* R=History.Find(StopRequest);
            if(R)R->Message=TEXT("압력(지원 시)·밸브·혼합 정지 적용 대기 · ")+UnconfirmedEquipment();
            if(R && State.Sequence>R->BaselineSequence && State.ProcessedControlRevision>=StopRevision && AllClosed())
            {
                FString Error;
                if(Send(EProcessCommand::Pause,TEXT("plant"),0,State.Epoch,PauseRevision,Error))
                { StopStage=EProcessStopStage::Pausing;R->Message=TEXT("압력 0·연결부 공기 차단(지원 시)·모든 밸브 닫힘·계산 적용 RPM 0 확인 · 계산 정지 확인 중"); }
                else FailStop(TEXT("계산 일시정지 요청 실패: ")+Error,Now,Send);
            }
        }
        else if(StopStage==EProcessStopStage::Pausing && State.ProcessedControlRevision>=PauseRevision &&
            State.Execution==EPlantExecutionState::Paused && !State.RequestedRunning && AllClosed())
        {
            StopStage=EProcessStopStage::Complete;ManualGranted=true;
            if(auto* R=History.Find(StopRequest)){R->Status=EProcessCommandStatus::Applied;R->Message=FString::Printf(TEXT("시뮬레이션 정지 완료 · 압력 설정 0·연결부 공기 차단/유량 0(지원 시), 제어 가능한 %d개 밸브 닫힘, 계산 적용 RPM 0, 작업자 일시정지 확인"),Snapshot.ExpectedValveCount());}
        }
    }
    for(auto& Pair:History)
    {
        auto& R=Pair.Value;
        if((R.Command==EProcessCommand::PurgePressure||R.Command==EProcessCommand::PurgeEnabled)&&R.Revision>0&&(PlantPurgeFor(State,ProcessPlantBinding::SupplierIndex(R.EquipmentId)).CancelledRevision)>=R.Revision&&
            (R.IsPending()||R.Status==EProcessCommandStatus::Applied))
        {R.Status=EProcessCommandStatus::Failed;R.Message=TEXT("연결부 공기 요청이 작업자에서 취소되었습니다. 최신 상태 확인 후 새 요청으로 재시도하세요.");}
        if(!R.IsPending() || R.UsesStopSequence)continue;
        if(R.Command==EProcessCommand::Pressure&&R.Revision>0&&State.TransferPressureRejectedRevision==R.Revision)
        {R.Status=EProcessCommandStatus::Rejected;R.Message=TEXT("현재 구간이 종료·취소되었거나 유로의 압력 적용 조건을 충족하지 않아 작업자가 요청을 거부했습니다.");continue;}
        if(R.SpeedRun>0&&State.SpeedRejectedRevision==R.Revision){
            R.Status=EProcessCommandStatus::Rejected;R.Message=TEXT("현재 혼합 운전 또는 요청 유효 시간이 종료되었습니다.");continue;
        }
        if(R.Command==EProcessCommand::RecoverBatch&&R.Revision>0&&State.Recovery.RejectedRevision==R.Revision)
        {R.Status=EProcessCommandStatus::Rejected;R.Message=State.Recovery.Reason;continue;}
        if((R.Command==EProcessCommand::BeginB||R.Command==EProcessCommand::CombineAB||R.Command==EProcessCommand::BeginAdditive)&&R.Revision>0&&State.SequentialBatch.RejectedRevision==R.Revision)
        {R.Status=EProcessCommandStatus::Rejected;R.Message=State.SequentialBatch.Reason;continue;}
        if(R.Command==EProcessCommand::FinalizeADose&&R.Revision>0&&State.SupplyABatch.DoseRejectedRevision==R.Revision)
        {R.Status=EProcessCommandStatus::Rejected;R.Message=State.SupplyABatch.DoseReason;continue;}
        if(R.PreparedOpening&&State.FeedPreparation.RequestRevision==R.Revision)
        {
            const auto& P=State.FeedPreparation;
            if(P.State==EPlantFeedPreparationState::Failed||P.State==EPlantFeedPreparationState::Cancelled||P.State==EPlantFeedPreparationState::Empty)
            {R.Status=EProcessCommandStatus::Failed;R.Message=P.Reason;continue;}
            R.Message=P.Reason;
        }
        if(R.Command==EProcessCommand::Valve&&(ProcessPlantBinding::SupplierIndex(R.EquipmentId)>=0)&&R.Value==0&&(PlantBrakeFor(State,ProcessPlantBinding::SupplierIndex(R.EquipmentId)).Supported)){
            const auto& B=PlantBrakeFor(State,ProcessPlantBinding::SupplierIndex(R.EquipmentId));
            R.Message=!B.Valid?TEXT("A 제동 상태 미확인"):(B.Required&&!B.Applied?TEXT("A 공급 제동 적용 확인 중"):
                FString::Printf(TEXT("게이트 비움·실제 닫힘 확인 중 · 점유 %d개 · 닫힘 보호 유지"),B.GateOccupancyCount));
        }
        if(State.MixerDrive.Supported&&(R.Command==EProcessCommand::MixerEnabled||R.Command==EProcessCommand::MixerRPM)){
            if(State.MixerDrive.Tripped&&R.Value!=0){R.Status=EProcessCommandStatus::Failed;R.Message=TEXT("혼합기 과부하 정지 · 부하를 해소하고 정지 후 재시작하세요.");continue;}
            if(State.Execution==EPlantExecutionState::Running&&State.PhysicalSeconds-R.MotionStartSeconds<60)R.Deadline=Now+CommandTimeoutSeconds;
            R.Message=FString::Printf(TEXT("전동 구동 응답 대기 · 실제 %.3f RPM · %.1f W"),State.AppliedRPM,State.MixerDrive.ElectricalWatts);
        }
        if(R.Command==EProcessCommand::Valve&&!State.ValveActuators.IsEmpty()){
            const int32 VI=ValveIndex(State,R.EquipmentId);
            if(State.ValveActuators.IsValidIndex(VI)){const auto& V=State.ValveActuators[VI];
                if(V.Tripped&&State.ProcessedControlRevision>=R.Revision&&State.Sequence>R.BaselineSequence){R.Status=EProcessCommandStatus::Failed;R.Message=TEXT("밸브 과부하 정지 · 하중 제거 후 반대 방향 요청 또는 초기화 필요");continue;}
                if(State.Execution==EPlantExecutionState::Running&&State.PhysicalSeconds-R.MotionStartSeconds<60&&(!R.PreparedOpening||State.FeedPreparation.State==EPlantFeedPreparationState::Opened))R.Deadline=Now+CommandTimeoutSeconds;
                const TCHAR* Motion=V.AngularSpeedDegrees<0?TEXT("닫는 중"):V.AngularSpeedDegrees>0?TEXT("여는 중"):
                    R.Value?TEXT("열기 요청"):TEXT("닫기 요청");
                R.Message=FString::Printf(TEXT("%s · %s %.1f° · %s 끝 위치 확인 중"),
                    *ProcessPlantBinding::ValveLabel(R.EquipmentId),Motion,V.AngleDegrees,R.Value&&V.TargetAngleDegrees>0&&V.TargetAngleDegrees<89.9?TEXT("부분 개방"):R.Value?TEXT("열림"):TEXT("닫힘"));
            }
        }
        if(State.Sequence>R.BaselineSequence && (R.SpeedRun>0||State.ProcessedControlRevision>=R.Revision) && Matches(R))
        {
            R.Status=EProcessCommandStatus::Applied;
            R.ConfirmedSequence=State.Sequence;
            R.ConfirmedSimulationSeconds=State.PhysicalSeconds;
            R.Message=R.Command==EProcessCommand::Valve && !R.UsesStopSequence && !R.PreparedOpening && !State.ValveActuators.IsEmpty() &&
                (R.Value==0 || (State.ValveActuators.IsValidIndex(ValveIndex(State,R.EquipmentId)) && State.ValveActuators[ValveIndex(State,R.EquipmentId)].Open)) ?
                (R.Value==0?TEXT("닫힘 확인 · 작업자 끝 위치 응답"):TEXT("열림 확인 · 작업자 끝 위치 응답")):
                R.Command==EProcessCommand::MixerRPM && !State.WorkerMixerEnabled ?
                TEXT("목표 회전속도 저장 확인 · 혼합기는 정지 상태를 유지합니다."):TEXT("적용 완료 · 요청 이후 작업자 확인값 기준");
        }
        else if(Now>=R.Deadline)
        {
            R.TimedOut=true;
            R.Status=R.PreparedOpening?EProcessCommandStatus::Failed:EProcessCommandStatus::Unknown;
            R.Message=R.PreparedOpening?TEXT("공급 완료 확인 시간 초과 · 대기 개방 취소 · 상태 확인 후 새 요청으로 재시도하세요."):
                TEXT("제한 시간 안에 적용을 확인하지 못했습니다. 요청은 자동 취소되지 않습니다. 최신 상태 확인 또는 전체 정지가 필요합니다.");
            if(!R.PreparedOpening)ManualGranted=false;
        }
    }
}

FString FProcessControlMachine::UnconfirmedEquipment() const
{
    TArray<FString> Names;
    if(!ProcessPlantBinding::SupportedCount(Snapshot.RequestedSuppliers.Num()))Names.Add(TEXT("공급기 구성 미확인"));
    for(int32 I=0;I<Snapshot.RequestedSuppliers.Num();++I)if(Snapshot.RequestedSuppliers[I]||(Snapshot.AppliedSupplierMask&(1<<I)))Names.Add(FString::Printf(TEXT("공급 %c"),TCHAR('A'+I)));
    for(int32 I=0;I<6;++I){
        const auto& Brake=PlantBrakeFor(Snapshot,I);
        if(Brake.Supported&&(!Brake.Valid||(Brake.Required&&!Brake.Applied)))
            Names.Add(FString::Printf(TEXT("%c 공급 피더 제동 적용"),TCHAR('A'+I)));
        const auto& Air=PlantPurgeFor(Snapshot,I);
        if(Air.Supported&&(!Air.Valid||Air.RequestedEnabled||Air.AppliedEnabled||Air.RequestedGaugePa!=0||Air.AppliedGaugePa!=0||Air.FlowM3s!=0))
            Names.Add(FString::Printf(TEXT("공급 %c 연결부 공기 차단·압력 0·유량 0"),TCHAR('A'+I)));
    }
    for(int32 I=0;I<Snapshot.InletCount;++I){
        const int32 K=Snapshot.RequestedSuppliers.Num()+2+I;
        if(!Snapshot.HasInlet(I)||(Snapshot.RequestedInlets&(1u<<I))||Snapshot.ValveActuators[K].Tripped||!Snapshot.ValveActuators[K].Closed)
            Names.Add(ProcessPlantBinding::ValveLabel(ProcessPlantBinding::InletId(I)));
    }
    if(Snapshot.AppliedHopperOpen||Snapshot.RequestedHopperOpen)Names.Add(TEXT("칭량호퍼 출구"));
    if(Snapshot.AppliedReceiverOpen||Snapshot.RequestedReceiverOpen)Names.Add(TEXT("수취호퍼 출구"));
    if(Snapshot.PressureControlEnabled)
    {
        const TCHAR* PressureNames[]={TEXT("공급 공통 압력 설정 0 (지원 공급호퍼 전체)"),TEXT("칭량호퍼 압력 설정 0"),TEXT("수취 흡입 압력 설정 0")};
        for(int32 I=0;I<Snapshot.RequestedSuppliers.Num();++I)
            if(!Snapshot.AppliedPressureValid||Snapshot.SupplierPressure(I,false)!=0||Snapshot.SupplierPressure(I,true)!=0)
                Names.Add(FString::Printf(TEXT("공급 %c 압력 설정 0"),'A'+I));
        for(int32 I=1;I<3;++I)if(!Snapshot.AppliedPressureValid||Snapshot.RequestedGaugePressurePa[I]!=0||Snapshot.AppliedGaugePressurePa[I]!=0)
            Names.Add(PressureNames[I]);
    }
    if(!Snapshot.AppliedRPMValid||Snapshot.AppliedRPM!=0||Snapshot.WorkerMixerEnabled||Snapshot.RequestedMixerEnabled)Names.Add(TEXT("혼합기 계산 적용 RPM 0"));
    if(Names.IsEmpty())Names.Add(TEXT("작업자 일시정지 확인"));
    return FString::Join(Names,TEXT(", "));
}

FString FProcessControlMachine::StopDescription() const
{
    switch(StopStage){
    case EProcessStopStage::Requested:return TEXT("정지 요청 중 · 닫힘 처리에 필요한 계산 유지/재개");
    case EProcessStopStage::Closing:return TEXT("압력(지원 시)·밸브·혼합 정지 적용 대기 · 계산 유지/재개 후 다시 일시정지");
    case EProcessStopStage::Pausing:return TEXT("계산 정지 확인 중");
    case EProcessStopStage::Complete:
        if(!ManualGranted)return TEXT("상태 재확인 필요 · 수동 운전 허용 보류");
        if(Snapshot.Execution==EPlantExecutionState::Running)return TEXT("수동 운전 중");
        if(Snapshot.Execution==EPlantExecutionState::PauseRequested)return TEXT("계산 일시정지 확인 중");
        if(Snapshot.Execution==EPlantExecutionState::ResumeRequested)return TEXT("계산 재개 확인 중");
        return AllClosed()?TEXT("시뮬레이션 정지 완료 · 수동 조작 허용"):TEXT("수동 모드 · 계산만 일시정지 · 장비 요청 유지");
    case EProcessStopStage::Failed:
        if(FreezeState==EProcessFreezeState::Awaiting)return TEXT("정지 실패 · 계산 동결 응답 확인 중");
        if(FreezeState==EProcessFreezeState::Confirmed)return TEXT("정지 실패 · 계산 동결 확인 · 전체 정지 다시 시도 필요");
        if(FreezeState==EProcessFreezeState::Unconfirmed)return TEXT("정지 실패 · 계산 동결 미확인 · 수동 운전 차단");
        return TEXT("정지 실패 · 수동 운전 허용 보류");
    default:
        if(InStartupStandby())return TEXT("설정 대기 · 운전 시작 전");
        if(Snapshot.Execution==EPlantExecutionState::Initializing)return TEXT("설비 준비 중");
        if(ManualGranted&&Snapshot.Execution==EPlantExecutionState::Running)return TEXT("수동 운전 중");
        return TEXT("장비 조회 중 · 수동 조작 전 전체 정지 확인 필요");}
}

FString FProcessControlMachine::StatusText(EProcessCommandStatus S)
{
    switch(S){case EProcessCommandStatus::Accepted:return TEXT("접수");case EProcessCommandStatus::Processing:return TEXT("처리 중");
    case EProcessCommandStatus::Applied:return TEXT("적용 완료");case EProcessCommandStatus::Rejected:return TEXT("거부");
    case EProcessCommandStatus::Failed:return TEXT("실패");default:return TEXT("결과 미확인");}
}
