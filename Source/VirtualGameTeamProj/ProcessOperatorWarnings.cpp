#include "ProcessControlService.h"
#include "ProcessPlantBinding.h"

namespace
{
FString ValveEquipment(int32 Index,int32 Suppliers)
{
    if(Index<Suppliers)return ProcessPlantBinding::SupplierId(Index);
    if(Index==Suppliers)return TEXT("weigher");
    if(Index==Suppliers+1)return TEXT("receiver");
    return ProcessPlantBinding::InletId(Index-Suppliers-2);
}
}

void UProcessControlService::RecordWarningEvent(const FProcessOperatorWarning& W,bool Raised)
{
    const FString Entry=FString::Printf(TEXT("%.6f 해석초 · %s · %s · %s"),State.Snapshot.PhysicalSeconds,
        Raised?TEXT("발생"):TEXT("현재 경고 종료"),*W.Label,*W.Observation)+TEXT(" · ")+W.Occurrence.ToString(EGuidFormats::DigitsWithHyphens);
    if(WarningEvents.Num()==32)WarningEvents.RemoveAt(0);
    WarningEvents.Add(Entry);
}

FString UProcessControlService::WarningProcessState() const
{
    if(State.IsStopping())return TEXT("전체 정지 진행 중");
    if(State.StopStage==EProcessStopStage::Failed)return TEXT("전체 정지 미확인");
    if(State.ConfirmedStop())return TEXT("정지 완료 · 장비 상태 확인");
    if(AutoRun.State.Active)return FProcessAutoRun::StageText(AutoRun.State.Stage);
    switch(State.Snapshot.Execution){
    case EPlantExecutionState::Paused:return TEXT("계산 일시정지");
    case EPlantExecutionState::Running:return TEXT("계산 실행 중");
    case EPlantExecutionState::PauseRequested:return TEXT("계산 일시정지 확인 중");
    default:return TEXT("계산 상태 확인 중");
    }
}

FString UProcessControlService::WarningNextAction(const FProcessOperatorWarning& W) const
{
    if(State.IsStopping())return TEXT("장비의 정지 응답을 기다리세요.");
    return W.Action;
}

void UProcessControlService::UpdateWarningScope(double Now)
{
    const auto& S=State.Snapshot;
    auto& A=AutoRun.State;
    if(!State.Connected)return; // A lost publication cannot confirm resolution.
    const bool SameRun=A.Connection==State.Connection && A.Epoch==S.Epoch;
    const FGuid Batch=SameRun?A.RunId:FGuid();
    const bool NewConnection=WarningConnection!=State.Connection || WarningEpoch!=S.Epoch;
    if(NewConnection || Batch!=WarningBatch){
        if(NewConnection)Interventions.Reset();
        ValveIntent.Reset();PressureIntent.Reset();IntentSequence=-1;
        WarningEvents.Reset();
        Warnings.Reset();
        ResolvedTimeouts.Reset();
        WarningConnection=State.Connection;
        WarningEpoch=S.Epoch;
        WarningBatchSince=NewConnection?0:Now;
        WarningBatch=Batch;
    }
}

void UProcessControlService::SetOperatorWarning(const FString& Kind,const FString& Id,bool Present,
    const FString& Label,const FString& Observation,const FString& Action,const FString& Diagnostic)
{
    const auto& S=State.Snapshot;
        const FString Key=Kind+TEXT("/")+Id;
        const int32 Index=Warnings.IndexOfByPredicate([&](const auto& W){return W.Key==Key;});
        if(!Present){
            if(Index!=INDEX_NONE){
                UE_LOG(LogTemp,Display,TEXT("PROCESS_WARNING_END id=%s key=%s epoch=%lld seq=%lld"),
                    *Warnings[Index].Occurrence.ToString(),*Key,S.Epoch,S.Sequence);
                RecordWarningEvent(Warnings[Index],false);
                Warnings.RemoveAt(Index);
            }
            return;
        }
        auto& W=Index==INDEX_NONE?Warnings.AddDefaulted_GetRef():Warnings[Index];
        if(Index==INDEX_NONE){
            W.Occurrence=FGuid::NewGuid();
            W.FirstSimulationSeconds=S.PhysicalSeconds;
            UE_LOG(LogTemp,Warning,TEXT("PROCESS_WARNING id=%s key=%s batch=%s epoch=%lld seq=%lld t=%.9f %s %s %s"),
                *W.Occurrence.ToString(),*Key,*WarningBatch.ToString(),S.Epoch,S.Sequence,S.PhysicalSeconds,*Label,*Observation,*Diagnostic);
        }
        W.Key=Key;W.Equipment=Id;W.Label=Label;W.Observation=Observation;W.Action=Action;W.Diagnostic=Diagnostic;
        if(Index==INDEX_NONE)RecordWarningEvent(W,true);
}

void UProcessControlService::ObserveOperatorWarnings(double Now)
{
    UpdateWarningScope(Now);
    const auto& S=State.Snapshot;
    auto& A=AutoRun.State;
    const bool SameRun=A.Connection==State.Connection&&A.Epoch==S.Epoch;
    if(!State.Fresh(Now) || !S.Error.IsEmpty() || !ProcessPlantBinding::SupportedCount(S.RequestedSuppliers.Num()))return;

    // Evaluate a condition only when its evidence is available. Missing optional
    // telemetry neither raises nor clears a previously observed condition.
    TMap<FString,const FProcessCommandRecord*> ValveRequests,PressureRequests;
    for(const auto& Pair:State.History){
        const auto& R=Pair.Value;
        if(R.Connection!=State.Connection || R.Epoch!=S.Epoch || R.Revision<=0 ||
           R.UsesStopSequence || R.AcceptedAt<WarningBatchSince)continue;
        const bool Pressure=R.Command==EProcessCommand::Pressure && !R.AutomaticPressure;
        if(!Pressure && R.Command!=EProcessCommand::Valve)continue;
        auto& Requests=Pressure?PressureRequests:ValveRequests;
        const auto* Existing=Requests.Find(R.EquipmentId);
        if(!Existing || (*Existing)->Revision<R.Revision)Requests.Add(R.EquipmentId,&R);
    }
    const auto* Stop=State.History.Find(State.StopRequest);
    const bool StopTimeout=State.StopStage==EProcessStopStage::Failed && Stop && Stop->TimedOut;
    const int32 Suppliers=S.RequestedSuppliers.Num();
    for(int32 I=0;I<S.ExpectedValveCount();++I){
        const FString Id=ValveEquipment(I,Suppliers),Label=ProcessPlantBinding::ValveLabel(Id);
        if(Id.IsEmpty())continue;
        SetOperatorWarning(TEXT("guard"),Id,(S.ClosureGuardMask&(1u<<I))!=0,Label,TEXT("닫힘 보호 작동 · 입자가 닫힘 영역에 있습니다."),
            TEXT("장비 상세에서 입자가 빠져나갔는지 확인하세요."));
        const auto* V=S.ValveActuators.IsValidIndex(I)?&S.ValveActuators[I]:nullptr;
        if(V)SetOperatorWarning(TEXT("overload"),Id,V->Tripped,Label,TEXT("밸브 과부하 정지"),TEXT("장비 상세에서 구동 하중을 확인하세요."));
        const auto* R=ValveRequests.FindRef(Id);
        // A superseding stop owns the targets. A past timeout must not reappear
        // just because the same valve subsequently moves away from its endpoint.
        if(R && R->TimedOut && (State.WorkerConfirms(*R) ||
           (Stop && Stop->AcceptedAt>=R->AcceptedAt && State.ConfirmedStop())))
            ResolvedTimeouts.Add(R->RequestId);
        const bool Timeout=R && R->TimedOut && !ResolvedTimeouts.Contains(R->RequestId);
        SetOperatorWarning(TEXT("timeout"),Id,Timeout,Label,TEXT("밸브 명령 응답 시간 초과"),TEXT("장비 상세에서 요청 결과를 확인하세요."),
            Timeout?R->Message:FString());
        const bool Close=StopTimeout || !R || R->Value==0;
        const bool Powered=S.InletCount>0 || !S.ValveActuators.IsEmpty();
        const bool LegacyOpen=I<Suppliers?(S.AppliedSupplierMask&(1<<I))!=0:I==Suppliers?S.AppliedHopperOpen:S.AppliedReceiverOpen;
        const bool AtEndpoint=Powered?(V && !V->Tripped && (Close?V->Closed:V->Open)):(Close!=LegacyOpen);
        const bool EndpointMissing=(StopTimeout || Timeout) && !AtEndpoint;
        SetOperatorWarning(TEXT("endpoint"),Id,EndpointMissing,Label,Close?TEXT("닫힘 끝 위치 미확인"):TEXT("열림 끝 위치 미확인"),
            TEXT("장비 상세에서 실제 위치와 보호 상태를 확인하세요."));
    }
    // A timed-out pressure command is evidence of an unconfirmed setting.
    // Zero flow, including on a closed path, is never an alarm predicate.
    for(int32 I=0;I<Suppliers+2;++I){
        const FString Id=ValveEquipment(I,Suppliers);
        const auto* R=PressureRequests.FindRef(Id);
        if(R && R->TimedOut && (State.WorkerConfirms(*R) ||
           (Stop && Stop->AcceptedAt>=R->AcceptedAt && State.ConfirmedStop())))
            ResolvedTimeouts.Add(R->RequestId);
        const bool Timeout=R && R->TimedOut && R->AcceptedAt>=WarningBatchSince && !ResolvedTimeouts.Contains(R->RequestId);
        const FString Label=I<Suppliers?FString::Printf(TEXT("공급 %c 호퍼"),'A'+I):I==Suppliers?TEXT("WH-101"):TEXT("RH-201");
        SetOperatorWarning(TEXT("pressure-timeout"),Id,Timeout,Label,TEXT("압력 요청 시간 초과 · 적용 미확인"),
            TEXT("장비 상세에서 요청 압력과 실제 적용 압력을 확인하세요."),Timeout?R->Message:FString());
    }
    if(S.MixerDrive.Supported)SetOperatorWarning(TEXT("overload"),TEXT("mixer"),S.MixerDrive.Tripped,TEXT("MX-301 · 혼합기"),
        TEXT("혼합기 과부하 정지"),TEXT("장비 상세에서 구동 하중을 확인하세요."));

    const bool CurrentDose=SameRun && A.BatchRevision>0 && A.BatchRevision==S.SupplyABatch.CaptureRevision;
    if(SameRun && (A.StalledStage==EProcessAutoStage::Idle || (CurrentDose && S.SupplyABatch.Valid))){
        if(A.StalledStage!=EProcessAutoStage::Idle && FProcessAutoRun::ProgressSignature(S)!=A.StalledDistribution)
            A.StalledStage=EProcessAutoStage::Idle; // retire the observation as soon as distribution changes
        const auto& B=S.SupplyABatch;
        const bool Transfer=A.StalledStage==EProcessAutoStage::Transferring;
        const bool Mixer=A.StalledStage==EProcessAutoStage::FeedingMixer;
        const FString Id=Transfer?FString(TEXT("weigher")):Mixer?FString(TEXT("receiver")):FString(ProcessPlantBinding::SupplierId(A.ActiveSupplier));
        const FString Label=Transfer?FString(TEXT("WH-101 → RH-201")):Mixer?FString(TEXT("RH-201 → MX-301")):
            FString::Printf(TEXT("%c 공급 배관"),'A'+A.ActiveSupplier);
        const int32 Count=Transfer?B.PipeCount:Mixer?B.MixerConnectorCount:B.ConnectorCount;
        // Report the watchdog's observation site and its current inventory.
        // A feeding stall may occur before any particle enters the connection.
        const bool Stalled=A.StalledStage!=EProcessAutoStage::Idle && !A.RecoveryAbandoned &&
            (A.Stage==EProcessAutoStage::Stopping || A.Stage==EProcessAutoStage::Failed || A.RecoveryPending);
        SetOperatorWarning(TEXT("stall"),Id,Stalled,Label,
            Count>0?FString::Printf(TEXT("입자 %d개 남음 · 이송 정체 감지"),Count):FString(TEXT("잔량 분포 변화 없음 · 이송 정체 감지")),
            TEXT("장비 상세에서 원료 위치를 확인하세요."));
        if(!Stalled){
            for(const TCHAR* Other:{TEXT("weigher"),TEXT("receiver")})
                if(Id!=Other)SetOperatorWarning(TEXT("stall"),Other,false,FString(),FString(),FString());
        }
    }
    const auto& R=S.Recovery;
    if(!SameRun || !A.RecoveryPending || A.RecoveryAbandoned){
        const auto* Foreign=Warnings.FindByPredicate([](const auto& W){return W.Key.StartsWith(TEXT("foreign/"));});
        if(Foreign){
            const FString Equipment=Foreign->Equipment;
            SetOperatorWarning(TEXT("foreign"),Equipment,false,FString(),FString(),FString());
        }
    }else if(CurrentDose && R.Supported && !R.ForeignIds.IsEmpty() && !R.ForeignRegions.IsEmpty() && !R.ForeignSuppliers.IsEmpty()){
        const int32 SupplierIndex=R.ForeignSuppliers[0];
        const FString Region=R.ForeignRegions[0];
        FString Where=Region,Id=TEXT("weigher");
        if(Region==TEXT("칭량호퍼") || Region==TEXT("weigher"))Where=TEXT("WH-101");
        else if(Region==TEXT("수취호퍼") || Region==TEXT("receiver")){Where=TEXT("RH-201");Id=TEXT("receiver");}
        else if(Region.Contains(TEXT("혼합")))Id=TEXT("mixer");
        else if(Region.Contains(TEXT("수취")))Id=TEXT("receiver");
        else if(Region.StartsWith(TEXT("공급 연결부 "))){
            int32 Route=INDEX_NONE;
            if(LexTryParseString(Route,*Region.RightChop(FString(TEXT("공급 연결부 ")).Len())) && Route>=0 && Route<6)
                Id=ProcessPlantBinding::SupplierId(Route);
        }
        const FString Material=SupplierIndex>=0&&SupplierIndex<6?FString::Printf(TEXT("%c 원료"),'A'+SupplierIndex):FString(TEXT("출처 미확인 원료"));
        const FString Fact=Region==TEXT("선행 원료 수취호퍼 이탈")?Material+TEXT(" · RH-201 보관 구역 이탈 확인"):
            TEXT("예정에 없던 ")+Material+TEXT(" · ")+Where+TEXT("에서 확인");
        SetOperatorWarning(TEXT("foreign"),Id,true,Where,Fact+TEXT(". 자동 재개가 차단됐습니다."),
            TEXT("배치 상태 확인에서 유입 기록을 확인하세요."),FString::Printf(TEXT("최초 확인 ID %d · 공급원 %d · 유입 구역 %s"),R.ForeignIds[0],SupplierIndex,*Region));
    }
}
