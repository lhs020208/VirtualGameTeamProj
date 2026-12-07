#include "ProcessControlService.h"
#include "ProcessOperatingReadout.h"
#include "ProcessDisplay.h"
#include "ProcessPlantBinding.h"

namespace {
FString Gauge(double Pa)
{
    const auto N=ProcessDisplay::Number(Pa/PlantControl::PaPerKPa);
    return Pa>0?TEXT("+")+N:N;
}

double HopperPa(const FPlantSimulationSnapshot& S,const FString& Id,bool Applied)
{
    const int32 Supplier=ProcessPlantBinding::SupplierIndex(Id);
    if(Supplier!=INDEX_NONE)return S.SupplierPressure(Supplier,Applied);
    const auto& P=Applied?S.AppliedGaugePressurePa:S.RequestedGaugePressurePa;
    return Id==TEXT("weigher")?P.Y:P.Z;
}

FString HopperName(const FString& Id)
{
    const int32 Supplier=ProcessPlantBinding::SupplierIndex(Id);
    return Supplier!=INDEX_NONE?FString::Printf(TEXT("공급 %c"),'A'+Supplier):
        Id==TEXT("weigher")?FString(TEXT("WH-101")):FString(TEXT("RH-201"));
}

int32 DriveIndex(const FPlantSimulationSnapshot& S,const FString& Id)
{
    const int32 N=S.RequestedSuppliers.Num(),Inlet=ProcessPlantBinding::InletIndex(Id);
    if(Inlet!=INDEX_NONE)return N+2+Inlet;
    if(Id==TEXT("weigher"))return N;
    if(Id==TEXT("receiver"))return N+1;
    return ProcessPlantBinding::SupplierIndex(Id);
}
}

void UProcessControlService::RememberIntervention(const FProcessCommandRecord& R,bool Web)
{
    // Only called by the operator dispatch paths. No-op replays and admission failures have no upload.
    if(R.Revision<=0||R.UsesStopSequence||(!R.IsPending()&&R.Status!=EProcessCommandStatus::Applied)||
        Interventions.ContainsByPredicate([&](const auto& E){return E.Request==R.RequestId;}))return;
    if(Interventions.Num()>=64)Interventions.RemoveAt(0);
    auto& Event=Interventions.AddDefaulted_GetRef();
    Event.Request=R.RequestId;Event.Web=Web;Event.Batch=AutoRun.State.RunId;Event.Stop=State.StopRequest;
    const auto& S=State.Snapshot;
    Event.Before=TEXT("미확인");
    if(State.Fresh(R.AcceptedAt)&&S.Error.IsEmpty()){
        if(R.Command==EProcessCommand::Pressure){
            const double Pa=HopperPa(S,R.EquipmentId,true);
            if(S.AppliedPressureValid&&FMath::IsFinite(Pa))Event.Before=Gauge(Pa);
        }else{
            const int32 I=DriveIndex(S,R.EquipmentId);
            if(S.ValveActuators.IsValidIndex(I)&&FMath::IsFinite(S.ValveActuators[I].AngleDegrees))
                Event.Before=ProcessDisplay::Number(S.ValveActuators[I].AngleDegrees)+TEXT("°");
        }
    }
    if(R.Command==EProcessCommand::Pressure&&AutoRun.State.Active)
        Event.Scope=FProcessAutoRun::FeedPressureStage(AutoRun.State.Stage)?TEXT("이번 공급 구간"):TEXT("이번 이송 구간");
}

FString UProcessControlService::DescribeIntervention(const FIntervention& E,const FProcessCommandRecord& R,bool Compact) const
{
    const bool Pressure=R.Command==EProcessCommand::Pressure;
    const FString Origin=E.Web?TEXT("웹"):TEXT("언리얼");
    const FString Name=Pressure?HopperName(R.EquipmentId):ProcessPlantBinding::ValveLabel(R.EquipmentId);
    const bool Applied=R.Status==EProcessCommandStatus::Applied&&R.ConfirmedSequence>R.BaselineSequence;
    FString Value;
    if(Pressure){
        Value=Gauge(R.Value)+TEXT(" kPa(g)");
        if(Applied&&!Compact)Value=E.Before+TEXT(" → ")+Value;
    }else Value=R.Value?TEXT("열기"):TEXT("닫기");
    FString Status;
    if(Applied)Status=Pressure?TEXT("적용 확인"):(R.Value?TEXT("열림 확인"):TEXT("닫힘 확인"));
    else if(R.IsPending())Status=TEXT("요청 · 적용 대기");
    else Status=R.Status==EProcessCommandStatus::Applied?FString(TEXT("작업자 확인 미수신")):FProcessControlMachine::StatusText(R.Status);
    if(Compact)return TEXT("수동 개입 · ")+Origin+TEXT(" · ")+(Pressure?FString():Name+TEXT(" "))+Value+TEXT(" · ")+Status;
    FString Line=TEXT("수동 개입 · ")+Origin+TEXT(" · ")+Name+(Pressure?TEXT(" 압력 "):TEXT(" "))+Value+TEXT(" · ")+Status;
    if(!Pressure)Line+=TEXT(" · 요청 전 ")+E.Before;
    if(!E.Scope.IsEmpty())Line+=TEXT(" · ")+E.Scope;
    if(!Applied&&!R.IsPending())Line+=TEXT(" · ")+R.Message;
    return Line;
}

TArray<FString> UProcessControlService::InterventionHistory() const
{
    TArray<FString> Rows;
    for(const auto& E:Interventions){
        const auto* R=State.History.Find(E.Request);
        if(!R||R->Connection!=State.Connection||R->Epoch!=State.Snapshot.Epoch)continue;
        FString Row=TEXT("요청 ")+ProcessDisplay::Number(R->MotionStartSeconds)+TEXT(" 해석초 · ")+DescribeIntervention(E,*R,false);
        if(R->ConfirmedSequence>R->BaselineSequence)
            Row+=TEXT(" · 작업자 확인 ")+ProcessDisplay::Number(R->ConfirmedSimulationSeconds)+TEXT(" 해석초 · 스냅샷 ")+LexToString(R->ConfirmedSequence);
        Rows.Add(Row+TEXT(" · ")+R->RequestId.ToString(EGuidFormats::DigitsWithHyphens));
    }
    return Rows;
}

FString UProcessControlService::InterventionText(const FString& Equipment,bool Compact) const
{
    if(Equipment.IsEmpty()||State.IsStopping()||!State.Connected)return {};
    TArray<FString> Lines;
    bool SawPressure=false,SawValve=false;
    for(int32 I=Interventions.Num()-1;I>=0;--I){
        const auto& E=Interventions[I];
        const auto* R=State.History.Find(E.Request);
        if(!R||R->EquipmentId!=Equipment||R->Connection!=State.Connection||R->Epoch!=State.Snapshot.Epoch||
            E.Stop!=State.StopRequest||E.Batch!=AutoRun.State.RunId)continue;
        bool& Seen=R->Command==EProcessCommand::Pressure?SawPressure:SawValve;
        if(Seen)continue;
        Seen=true;
        if(!R->IsPending()&&R->Status!=EProcessCommandStatus::Applied)continue;
        if(!E.Scope.IsEmpty()){
            if(!AutoRun.State.Active||R->PressureSupplier!=AutoRun.State.ActiveSupplier)continue;
            if(R->PressureStage.IsValid()&&R->PressureStage!=AutoRun.State.PressureStageToken)continue;
            if(R->PressureTransfer>0&&AutoRun.PressureTransferId(State.Snapshot)!=R->PressureTransfer)continue;
            if(!FProcessAutoRun::FeedPressureStage(AutoRun.State.Stage)&&!FProcessAutoRun::TransferPressureStage(AutoRun.State.Stage))continue;
        }
        if(R->Command==EProcessCommand::Pressure&&!R->IsPending()&&HopperPa(State.Snapshot,Equipment,false)!=R->Value)continue;
        // A later automatic command for this same actuator supersedes the card, but not the audit entry.
        bool Superseded=false;
        for(const auto& Pair:State.History){
            const auto& Next=Pair.Value;
            if(Next.Connection==R->Connection&&Next.Epoch==R->Epoch&&Next.Command==R->Command&&Next.EquipmentId==Equipment&&
                Next.Revision>R->Revision&&Next.Status!=EProcessCommandStatus::Rejected){Superseded=true;break;}
        }
        if(!Superseded&&R->Command==EProcessCommand::Valve&&!R->IsPending()){
            const auto& S=State.Snapshot;
            const int32 ValveIndex=DriveIndex(S,Equipment),N=S.RequestedSuppliers.Num();
            if(ValveIndex<0||ValveIndex>=S.ExpectedValveCount())continue;
            const bool Requested=ValveIndex<N?S.RequestedSuppliers[ValveIndex]:ValveIndex==N?S.RequestedHopperOpen:
                ValveIndex==N+1?S.RequestedReceiverOpen:bool(S.RequestedInlets&(1u<<(ValveIndex-N-2)));
            if(Requested!=(R->Value!=0))continue;
        }
        if(!Superseded)Lines.Add(DescribeIntervention(E,*R,Compact));
    }
    return FString::Join(Lines,TEXT("\n"));
}

void UProcessControlService::ObserveCommandIntent(double Now)
{
    const auto& S=State.Snapshot;
    if(!State.Fresh(Now)||!S.Error.IsEmpty()||!ProcessPlantBinding::SupportedCount(S.RequestedSuppliers.Num())||
       S.Sequence<=IntentSequence)return;
    IntentSequence=S.Sequence;
    if(IntentStop!=State.StopRequest){
        IntentStop=State.StopRequest;
        ValveIntent.Reset();PressureIntent.Reset();
    }
    const bool Running=S.RequestedRunning&&S.Execution==EPlantExecutionState::Running&&!State.IsStopping();
    const bool Stopped=State.ConfirmedStop();
    if((!Running&&!Stopped)||S.ProcessedControlRevision<S.RequestedControlRevision)return;

    TMap<FString,const FProcessCommandRecord*> Valves,Pressures;
    for(const auto& Pair:State.History){
        const auto& R=Pair.Value;
        if(R.Connection!=State.Connection||R.Epoch!=S.Epoch||R.UsesStopSequence||R.Revision<=0||
           (R.Command!=EProcessCommand::Valve&&R.Command!=EProcessCommand::Pressure))continue;
        auto& Map=R.Command==EProcessCommand::Valve?Valves:Pressures;
        const auto* Last=Map.FindRef(R.EquipmentId);
        if(!Last||Last->Revision<R.Revision)Map.Add(R.EquipmentId,&R);
    }

    const int32 N=S.RequestedSuppliers.Num();
    for(int32 I=0;I<S.ExpectedValveCount();++I){
        const FString Id=I<N?FString(ProcessPlantBinding::SupplierId(I)):I==N?TEXT("weigher"):
            I==N+1?TEXT("receiver"):ProcessPlantBinding::InletId(I-N-2);
        const bool WantOpen=I<N?S.RequestedSuppliers[I]:I==N?S.RequestedHopperOpen:
            I==N+1?S.RequestedReceiverOpen:bool(S.RequestedInlets&(1u<<(I-N-2)));
        const auto* Request=Valves.FindRef(Id);
        const int64 Revision=Request?Request->Revision:0;
        auto& V=ValveIntent.FindOrAdd(Id);
        if(WantOpen||Revision!=V.Revision)V.Confirmed=false;
        V.Revision=Revision;
        if(!S.ValveActuators.IsValidIndex(I))continue;
        const auto& Drive=S.ValveActuators[I];
        if(Drive.Tripped||!FMath::IsFinite(Drive.AngleDegrees))continue;
        if(!Stopped&&Request&&(Request->IsPending()||S.ProcessedControlRevision<Revision))continue;
        if(Drive.Closed&&!WantOpen){
            V.Confirmed=true;V.ClosedAngle=Drive.AngleDegrees;
            SetOperatorWarning(TEXT("unexpected-open"),Id,false,{},{},{});
        }else if(WantOpen&&Drive.Open){
            SetOperatorWarning(TEXT("unexpected-open"),Id,false,{},{},{});
        }else if(Running&&!WantOpen&&V.Confirmed&&Drive.AngleDegrees>V.ClosedAngle){
            SetOperatorWarning(TEXT("unexpected-open"),Id,true,ProcessPlantBinding::ValveLabel(Id),
                TEXT("닫힘 명령 중 열림 감지"),TEXT("장비 상세에서 닫힘 요청과 실제 각도를 확인하세요."),
                TEXT("실제 각도 ")+ProcessDisplay::Number(Drive.AngleDegrees)+TEXT("°"));
        }
    }
    if(!S.PressureControlEnabled||!S.AppliedPressureValid)return;
    for(int32 I=0;I<N+2;++I){
        const FString Id=I<N?FString(ProcessPlantBinding::SupplierId(I)):I==N?TEXT("weigher"):TEXT("receiver");
        const auto* R=Pressures.FindRef(Id);
        const double Target=HopperPa(S,Id,false),Actual=HopperPa(S,Id,true);
        if(!FMath::IsFinite(Target)||!FMath::IsFinite(Actual))continue;
        const int64 Revision=R?R->Revision:0;
        auto& P=PressureIntent.FindOrAdd(Id);
        const FGuid Stage=AutoRun.State.Active?AutoRun.State.PressureStageToken:FGuid();
        if(Target!=P.Target||P.Revision!=Revision||P.Stage!=Stage)P.Confirmed=false;
        P.Revision=Revision;P.Stage=Stage;P.Target=Target;
        if(!Stopped&&R&&(R->IsPending()||S.PressureAppliedRevision<Revision))continue;
        // The solver vents the receiver to atmosphere during discharge and vacuum selector travel.
        const bool Vent=I==N+1&&Target<0&&(S.RequestedReceiverOpen||S.AppliedReceiverOpen||
            (S.ReceiverAssistFitted&&!S.ReceiverVacuumActive));
        if(Vent){
            P.Confirmed=false;
            if(Actual==0)SetOperatorWarning(TEXT("pressure-drift"),Id,false,{},{},{});
            continue;
        }
        // Same unrounded boundary comparison as FProcessControlMachine::Matches(Pressure).
        if(PlantControl::AppliedPressureMatches(Actual,Target)){
            P.Confirmed=true;
            SetOperatorWarning(TEXT("pressure-drift"),Id,false,{},{},{});
        }else if(Running&&P.Confirmed){
            SetOperatorWarning(TEXT("pressure-drift"),Id,true,HopperName(Id),
                TEXT("압력 이탈 · 요청 ")+Gauge(Target)+TEXT(" / 실제 ")+Gauge(Actual)+TEXT(" kPa(g)"),
                TEXT("장비 상세에서 현재 요청과 작업자 적용 압력을 확인하세요."));
        }
    }
}
