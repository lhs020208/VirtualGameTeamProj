#include "PlantSupplyABatch.h"
#include "PlantDoseValidation.h"

FPlantSupplyABatch::FPlantSupplyABatch(const powder::GranularConfig& C,const TArray<int32>& SourceLabels,
    const FPlantTransferTelemetry& M,const FPlantFeedPreparation& P,bool Enabled):Labels(SourceLabels),Geometry(C,Enabled),Mass(M),Preparation(P)
{
    PoweredValves=C.plant_powered_valves;
    ForeignSeen.Init(0,Labels.Num());
    Recovery.Supported=Enabled;
    State.Supported=Feed.Supported=Enabled;if(!Enabled)return;
    FPlantSimulationSnapshot Initial;Mass.Publish(Initial);Criteria=Initial.Transfer.Criteria;
    if(!Geometry.Error.IsEmpty()){State.Error=Geometry.Error;return;}
    if(Labels.Num()!=int32(C.count)||Mass.ParticleMassKg<=0){State.Error=TEXT("초기 입자 ID·공급 장비·질량 정보를 확인할 수 없습니다.");return;}
    const auto Gates=powder::plant_supplier_gates(C.plant_data);
    if(Gates.size()!=6){State.Error=TEXT("A 배치의 공급 게이트를 확인할 수 없습니다.");return;}
    for(int32 Label:Labels)if(Label<0||Label>=6){State.Error=TEXT("출처 불명 입자 · 장입 파일의 공급원 ID를 확인하세요.");return;}
    Sequential.Materials.SetNum(6);
    for(int32 Label:Labels)if(Sequential.Materials.IsValidIndex(Label))++Sequential.Materials[Label].InitialCount;
    LayoutValid=true;SelectSource(0);
}
void FPlantSupplyABatch::SelectSource(int32 Supplier)
{
    CloseRequestedIds.Reset();ClosedPassedIds.Reset();
    Sequential.ActiveSupplier=Supplier;

    IsA.Reset(Labels.Num());
    for(int32 Label:Labels)IsA.Add(Label==Supplier);
    SelectedDose.Reset();
    State=FPlantABatchSnapshot();
    State.Supported=true;
    State.InitialCount=State.TotalCount=Sequential.Materials[Supplier].InitialCount;
    State.InitialKg=State.TotalKg=State.TotalCount*Mass.ForSource(Sequential.ActiveSupplier);
}
// Sample ID membership when VT can release a particle between regular weighing publications.
void FPlantSupplyABatch::ObserveTransitArrivals(const std::vector<powder::Grain>& P)
{
    if(!LayoutValid||!State.Valid||State.DoseFinalized||State.CaptureRevision<=0||
       !Sequential.HasIndividualWeighingSource()||P.size()!=size_t(IsA.Num()))return;
    if(ArrivalCapture!=State.CaptureRevision){ArrivalCapture=State.CaptureRevision;SeenInWeigher.Reset();SeenKg=0;}
    for(int32 I=0;I<IsA.Num();++I){
        if(!Mass.Excluded(I)&&IsA[I]&&!SeenInWeigher.Contains(I)&&Mass.Classify(P[I])==EPlantMassRegion::Weighing){
            SeenInWeigher.Add(I);SeenKg+=Mass.ForId(I);
        }
    }
}
void FPlantSupplyABatch::Observe(const std::vector<powder::Grain>& P,double Time)
{
    if(!State.Supported||!LayoutValid)return;
    State.Valid=false;Feed.Valid=false;
    if(!State.Error.IsEmpty())return;
    if(P.size()!=size_t(IsA.Num())||!FMath::IsFinite(Time)||Time<State.ObservedSimulationSeconds)
    {State.Error=TEXT("A 배치의 입자 ID 또는 해석 시간 연속성이 끊겼습니다.");return;}
    State.ObservedSimulationSeconds=Time;
    Recovery.Valid=false;Recovery.ObservedSeconds=Time;
    if(Sequential.Materials.Num()!=6)return;
    for(int32 J=Recovery.ForeignIds.Num()-1;J>=0;--J){
        if(!Mass.Quarantined(Recovery.ForeignIds[J]))continue;
        Recovery.ForeignIds.RemoveAt(J);Recovery.ForeignSuppliers.RemoveAt(J);Recovery.ForeignRegions.RemoveAt(J);
    }
    Recovery.Materials.SetNum(6);
    for(int32 I=0;I<6;++I){Recovery.Materials[I]=FPlantRecoveryMaterial();Recovery.Materials[I].Supplier=I;}

    for(auto& Entry:Sequential.Materials){auto* M=&Entry;M->UnavailableCount=M->SourceCount=M->SelectedCount=M->ReceiverCount=M->MixerCount=M->ConnectorCount=0;M->CohortHash=1469598103934665603LL;}
    State.SourceCount=State.ConnectorCount=State.WeighingCount=State.PipeCount=State.ReceiverCount=State.MixerConnectorCount=State.MixerCount=State.UnknownCount=State.ForeignCount=0;
    State.InventorySourceCount=0;TArray<int32> CurrentWeighing;double ArrivedKg=0;
    State.ObservedCohortKg=0;Feed.ReceiverKg=Feed.ConnectorKg=Feed.MixerKg=0;
    const bool Track=State.CaptureRevision>0&&Sequential.HasIndividualWeighingSource()&&!State.DoseFinalized;
    if(ArrivalCapture!=State.CaptureRevision){ArrivalCapture=State.CaptureRevision;SeenInWeigher.Reset();SeenKg=0;}
    State.ExcludedCount=0;int32 EligibleCount=0;double EligibleKg=0;
    int32 HopperCount=0,Locations[5]={};double HopperKg=0;
    for(int32 I=0;I<IsA.Num();++I)
    {
        const bool Member=IsA[I]&&(!State.DoseFinalized||SelectedDose[I]);
        if(Mass.Excluded(I)){
            if(Member)++State.ExcludedCount;
            if(Sequential.Materials.IsValidIndex(Labels[I]))++Sequential.Materials[Labels[I]].UnavailableCount;
            continue;
        }
        if(Member){++EligibleCount;EligibleKg+=Mass.ForId(I);}
        const auto Region=Mass.Classify(P[I]);
        if(Region==EPlantMassRegion::Invalid){State.Error=TEXT("A 배치 관찰 중 유효하지 않은 입자 좌표가 있습니다.");return;}
        const int32 Path=Preparation.SupplyPath(P[I],I);
        const auto Downstream=Geometry.Classify(P[I]);
        // Reuse this exact classification for both current-cohort and per-material accounting.
        // Do not scan the full route geometry again for each ledger.
        const int32 Label=Labels[I];
        const auto GateState=Preparation.Passage(I);
        if (PoweredValves && (GateState==FPlantFeedPreparation::EPassage::Returned ||
            GateState==FPlantFeedPreparation::EPassage::Unverified ||
            (Region!=EPlantMassRegion::Outside && !Preparation.HasPassageHistory(I)))) {
            State.Error=FString::Printf(TEXT("공급 %c · 입자 ID %d 통과 이력과 실제 위치 불일치 · 해석 %.9f초"),
                TCHAR('A'+Label),I,Time);
            return;
        }
        const bool Held=Preparation.HeldBeforeInlet(Path,P[I],I);
        const bool AtGate=PoweredValves && !Preparation.HasPassageHistory(I) && Preparation.AtSupplyGate(I);
        const bool AtSource=Path==INDEX_NONE&&Region==EPlantMassRegion::Outside&&Downstream==EPlantMixerRegion::Outside&&(AtGate||((!PoweredValves||!Preparation.HasPassageHistory(I))&&Preparation.InSupplier(Label,P[I])));
        if(Sequential.Materials.IsValidIndex(Label)){
            auto& R=Recovery.Materials[Label];
            const auto& Cohort=Cohorts[Label];
            if(Cohort.IsValidIndex(I)&&Cohort[I])R.SelectedIds.Add(I);
            if(Region==EPlantMassRegion::Weighing)++R.Weighing;
            else if(Region==EPlantMassRegion::Pipe)++R.Pipe;
            else if(Region==EPlantMassRegion::Receiver)++R.Receiver;
            else if(Downstream==EPlantMixerRegion::Mixer)++R.Mixer;
            else if(Downstream==EPlantMixerRegion::Connector)++R.MixerConnector;
            else if(Path==Label){++R.SupplyConnector;R.SupplyConnectorIds.Add(I);}
            else if(AtSource||Held)++R.Source;
            else ++R.Unknown;
            if(PoweredValves ? Preparation.HasPassageHistory(I) : (Region==EPlantMassRegion::Weighing||Region==EPlantMassRegion::Pipe||Region==EPlantMassRegion::Receiver||Downstream!=EPlantMixerRegion::Outside||Path==Label)){
                R.PassedIds.Add(I);R.PassedKg+=Mass.ForId(I);
            }
            if(Region==EPlantMassRegion::Receiver)R.ReceiverIds.Add(I);
            if(Downstream==EPlantMixerRegion::Mixer)R.MixerIds.Add(I);

            auto& M=Sequential.Materials[Label];const auto& IDs=Cohorts[Label];
            if(AtSource)++M.SourceCount;
            if(IDs.IsValidIndex(I)&&IDs[I]){
                ++M.SelectedCount;M.CohortHash=int64(((uint64(M.CohortHash)^uint64(I))*1099511628211ULL)&0x7fffffffffffffffULL);
                if(Region==EPlantMassRegion::Receiver)++M.ReceiverCount;
                if(Downstream==EPlantMixerRegion::Mixer)++M.MixerCount;
                if(Downstream==EPlantMixerRegion::Connector)++M.ConnectorCount;
            }
        }
        if(IsA[I]&&Region==EPlantMassRegion::Weighing){CurrentWeighing.Add(I);ArrivedKg+=Mass.ForId(I);}
        if(Track){
            if(Region==EPlantMassRegion::Weighing){++HopperCount;HopperKg+=Mass.ForId(I);}
            else if(SeenInWeigher.Contains(I)){
                const int Loc=Region==EPlantMassRegion::Pipe?0:Region==EPlantMassRegion::Receiver?1:
                    Downstream==EPlantMixerRegion::Connector?2:Downstream==EPlantMixerRegion::Mixer?3:4;
                ++Locations[Loc];
            }
        }
        if(IsA[I]&&AtSource)++State.InventorySourceCount;
        if(!Sequential.Combined&&Label!=Sequential.ActiveSupplier&&Sequential.Materials.IsValidIndex(Label)&&Cohorts[Label].IsValidIndex(I)&&Cohorts[Label][I]){
            if(Region!=EPlantMassRegion::Receiver){++State.ForeignCount;Foreign(I,TEXT("선행 원료 수취호퍼 이탈"));}
            continue; // A is held, never included in B arrival or B final dose.
        }
        if(!IsA[I]||(State.DoseFinalized&&!SelectedDose[I])){
            const bool WasMixer=ExistingMixer.IsValidIndex(I)&&ExistingMixer[I];
            const bool Process=(Path!=INDEX_NONE&&!Held)||Region==EPlantMassRegion::Weighing||Region==EPlantMassRegion::Pipe||Region==EPlantMassRegion::Receiver||Downstream==EPlantMixerRegion::Connector;
            const bool NewMixer=Downstream==EPlantMixerRegion::Mixer&&!WasMixer&&State.CaptureRevision>0;
            const bool EscapedMixer=WasMixer&&Downstream!=EPlantMixerRegion::Mixer;
            if(Process||NewMixer||EscapedMixer){++State.ForeignCount;
                Foreign(I,Path!=INDEX_NONE?FString::Printf(TEXT("공급 연결부 %d"),Path):Region==EPlantMassRegion::Weighing?TEXT("칭량호퍼"):Region==EPlantMassRegion::Pipe?TEXT("이송 배관"):Region==EPlantMassRegion::Receiver?TEXT("수취호퍼"):Downstream==EPlantMixerRegion::Connector?TEXT("혼합 연결부"):TEXT("혼합기/보관 이탈"));
                if(Feed.OpeningRevision>0&&UnexpectedSeen.IsValidIndex(I)&&!UnexpectedSeen[I]){UnexpectedSeen[I]=1;++Feed.AdditionalInflowCount;}}
            continue;
        }
        State.ObservedCohortKg+=Mass.ForId(I);
        // Upstream membership is bounded by the selected hopper route above its gate.
        if(Region==EPlantMassRegion::Weighing)++State.WeighingCount;
        else if(Region==EPlantMassRegion::Pipe)++State.PipeCount;
        else if(Region==EPlantMassRegion::Receiver){++State.ReceiverCount;Feed.ReceiverKg+=Mass.ForId(I);}
        else if(Downstream==EPlantMixerRegion::Mixer){++State.MixerCount;Feed.MixerKg+=Mass.ForId(I);}
        else if(Downstream==EPlantMixerRegion::Connector){++State.MixerConnectorCount;Feed.ConnectorKg+=Mass.ForId(I);}
        else if(Held)++State.SourceCount;
        else if(Path==Sequential.ActiveSupplier)++State.ConnectorCount;
        else if(AtSource)++State.SourceCount;
        else ++State.UnknownCount;
    }
    if(State.ExcludedCount){State.TotalCount=EligibleCount;State.TotalKg=EligibleKg;}
    for(auto& Entry:Sequential.Materials){auto* M=&Entry;
        if(M->MixerCount>0&&M->FirstMixerSeconds<0)M->FirstMixerSeconds=Time;
        if(M->SelectedCount>0&&M->MixerCount==M->SelectedCount&&M->AllMixerSeconds<0)M->AllMixerSeconds=Time;
    }
    Sequential.A=Sequential.Materials[0];Sequential.B=Sequential.Materials[1];
    Sequential.Additive=Sequential.Materials[Sequential.AdditiveActive?Sequential.ActiveSupplier:2];
    // While an occupied gate is still open, publish the additional mass already through it.
    // Once actual closure is recorded this remains the immutable closure result.
    if(State.SupplyCloseRequestedRevision>0&&State.SupplyClosedRevision==0)
        State.ClosingExtraKg=Recovery.Materials[ActiveSupplier()].PassedKg-State.CloseRequestedPassedKg;
    if(CurrentWeighing!=WeighingIds||WeighingStableSince<0){WeighingIds=MoveTemp(CurrentWeighing);WeighingStableSince=Time;++State.WeighingSetRevision;}
    State.WeighingStableSeconds=Time-WeighingStableSince;
    State.Valid=State.Error.IsEmpty();Recovery.Valid=State.Valid&&State.UnknownCount==0;Feed.Valid=State.Valid;Feed.ObservedSimulationSeconds=Time;
    if(State.CaptureRevision>0&&Sequential.HasIndividualWeighingSource()&&!State.DoseFinalized){
        auto& Report=WeighingReport();
        for(int32 Id:WeighingIds)if(!SeenInWeigher.Contains(Id)){SeenInWeigher.Add(Id);SeenKg+=Mass.ForId(Id);}
        if(!Report.Rejected){
            Report.EverArrived=SeenInWeigher.Num();Report.EverKg=SeenKg;Report.HopperParticles=HopperCount;Report.HopperKg=HopperKg;
            const TCHAR* Names[]={TEXT("WH-101 하류 이송관"),TEXT("RH-201"),TEXT("믹서 연결부"),TEXT("MX-301"),TEXT("위치 미확인")};
            TArray<FString> Parts;
            for(int L=0;L<5;++L)if(Locations[L])Parts.Add(FString::Printf(TEXT("%s %d개"),Names[L],Locations[L]));
            Report.DepartedLocations=FString::Join(Parts,TEXT(" · "));
            Report.Capture=State.CaptureRevision;Report.Seconds=Time;
            Report.ArrivedCount=State.UnknownCount?INDEX_NONE:WeighingIds.Num();Report.ArrivedKg=ArrivedKg;
        }
    }
    if(Feed.OpeningRevision<=0)return;
    if(Feed.MixerKg>0&&Feed.FirstArrivalSimulationSeconds<0)Feed.FirstArrivalSimulationSeconds=Time;
    if(State.ForeignCount){
        Feed.State=EPlantTransferState::Indeterminate;Feed.Reason=TEXT("배치 외 원료 유입·기존 혼합 원료 이동 또는 대상 입자 구역 이탈");}
    if(Feed.State==EPlantTransferState::Indeterminate){StableSince=-1;Feed.StableSeconds=0;return;}
    const bool Within=State.MixerCount==State.TotalCount&&State.UnknownCount==0&&Feed.AdditionalInflowCount==0;
    if(!Within){StableSince=-1;Feed.StableSeconds=0;Feed.State=EPlantTransferState::Moving;Feed.Reason=TEXT("수취호퍼·혼합 연결부 잔류 확인 중");return;}
    if(StableSince<0)StableSince=Time;Feed.StableSeconds=Time-StableSince;
    Feed.State=Feed.StableSeconds>=Criteria.StableSimulationSeconds?EPlantTransferState::Complete:EPlantTransferState::Moving;
    Feed.Reason=Feed.State==EPlantTransferState::Complete?TEXT("이번 배치 전량 혼합기 도착·잔류0·안정 확인"):TEXT("혼합기 전량 도착 · 해석 시간으로 안정 관찰 중");
    if(Feed.State==EPlantTransferState::Complete&&Feed.CompleteSimulationSeconds<0)Feed.CompleteSimulationSeconds=Time;
}
bool FPlantSupplyABatch::Capture(const std::vector<powder::Grain>& P,double Time,int64 Revision,int32 Supplier)
{
    if(State.CaptureRevision==Revision&&Revision>0)return State.Valid&&Sequential.ActiveSupplier==Supplier;
    if(State.CaptureRevision||!State.Error.IsEmpty()||!Sequential.Materials.IsValidIndex(Supplier))return false;
    SelectSource(Supplier);
    Observe(P,Time);
    if(!State.Valid||Revision<=0||State.CaptureRevision||State.TotalCount<=0||State.SourceCount!=State.TotalCount||State.ForeignCount)
    {State.Error=TEXT("초기 A 원료 전량이 공급호퍼에 있고 공정이 비어 있는 새 배치만 시작할 수 있습니다. 초기화 후 확인하세요.");State.Valid=false;return false;}
    ExistingMixer.Init(0,IsA.Num());UnexpectedSeen.Init(0,IsA.Num());State.InitialMixerCount=0;
    for(int32 I=0;I<IsA.Num();++I)if(!IsA[I]&&Geometry.Classify(P[I])==EPlantMixerRegion::Mixer){ExistingMixer[I]=1;++State.InitialMixerCount;}
    Feed.InitialMixerKg=0;for(int32 I=0;I<ExistingMixer.Num();++I)if(ExistingMixer[I])Feed.InitialMixerKg+=Mass.ForId(I);
    State.CaptureRevision=Revision;State.CapturedSimulationSeconds=Time;return true;
}
bool FPlantSupplyABatch::VerifyOpening(const std::vector<powder::Grain>& P,double Time,int64 Revision)
{
    Observe(P,Time);
    return State.Valid&&Revision>0&&State.CaptureRevision==Revision&&State.TotalCount>0&&
        (State.WeighingCount==State.TotalCount||(RecoveryValid()&&State.DoseFinalized&&
         State.WeighingCount+State.PipeCount+State.ReceiverCount==State.TotalCount))&&State.ForeignCount==0&&State.UnknownCount==0;
}

void FPlantSupplyABatch::InvalidateCapture()
{
 if(!LayoutValid)return;
 Recovery=FPlantBatchRecoverySnapshot();Recovery.Supported=State.Supported;ForeignSeen.Init(0,Labels.Num());MixLastTime=-1;ReadyMixSeconds=-1;MixWasAutomatic=false;LastRecoveryAttempt=0;
 const bool Supported=State.Supported;State=FPlantABatchSnapshot();State.Supported=Supported;
 Sequential=FPlantSequentialBatchSnapshot();Sequential.Materials.SetNum(6);for(auto& IDs:Cohorts)IDs.Reset();
 InitialFeed=FPlantMixerFeedSnapshot();IsA.Reset();
 for(int32 Label:Labels){IsA.Add(Label==0);if(Label==0)++State.InitialCount;if(Sequential.Materials.IsValidIndex(Label))++Sequential.Materials[Label].InitialCount;}
 State.InitialKg=State.InitialCount*Mass.ForSource(Sequential.ActiveSupplier);
 State.CaptureRevision=0;State.CapturedSimulationSeconds=-1;State.InitialMixerCount=0;
 State.TotalCount=State.InitialCount;State.TotalKg=State.InitialKg;SelectedDose.Empty();WeighingIds.Empty();WeighingStableSince=-1;
 State.WeighingSetRevision=0;State.WeighingStableSeconds=0;State.DoseFinalized=false;
 State.DoseFinalizeRevision=State.DoseRejectedRevision=0;State.DoseReason.Empty();State.DoseFinalKg=State.DoseTargetKg=State.DoseToleranceKg=0;State.DoseFinalSimulationSeconds=-1;
 State.SupplyCloseRequestedRevision=State.SupplyClosedRevision=0;State.SupplyCloseRequestedSeconds=State.SupplyClosedSeconds=-1;
 State.CloseRequestedWeighingKg=State.CloseRequestedConnectorKg=State.CloseRequestedPassedKg=0;
 State.ClosedWeighingKg=State.ClosedConnectorKg=State.ClosedPassedKg=State.ClosingExtraKg=0;
 ExistingMixer.Empty();UnexpectedSeen.Empty();Feed=FPlantMixerFeedSnapshot();Feed.Supported=State.Supported;StableSince=-1;
}
void FPlantSupplyABatch::RejectDownstream(int64 Revision,const FString& Reason)
{
 Feed.RejectedRevision=Revision;Feed.State=EPlantTransferState::Indeterminate;Feed.Reason=Reason;Feed.StableSeconds=0;StableSince=-1;
}
bool FPlantSupplyABatch::BeginMixerFeed(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision)
{
 Observe(P,Time);
 if(RecoveryValid()&&State.CaptureRevision==CaptureRevision&&Feed.OpeningRevision>0&&
    Feed.State!=EPlantTransferState::Indeterminate&&(State.TotalCount>0||State.ExcludedCount)&&State.ForeignCount==0&&State.UnknownCount==0&&
    State.ReceiverCount+State.MixerConnectorCount+State.MixerCount==State.TotalCount){
  Feed.OpeningRevision=Revision;return true;
 }
 if(!State.Valid||CaptureRevision<=0||State.CaptureRevision!=CaptureRevision||(State.TotalCount<=0&&!State.ExcludedCount)||
    State.ReceiverCount!=State.TotalCount||State.ForeignCount||State.UnknownCount||Feed.OpeningRevision>0){
  RejectDownstream(Revision,TEXT("수취 출구 개방 직전 A 배치 전량·ID·잔류 조건 불일치"));return false;}
 if(AdditiveScheduled()&&(!Sequential.AdditiveReady||InitialFeed.MixerAppliedRevision<=0||
    InitialFeed.MixerAppliedSimulationSeconds<0||Sequential.AdditiveReadySeconds<0||
    ReadyMixSeconds<0||ReadyMixSeconds>Sequential.AdditiveDelaySeconds+1e-12||
    Time<InitialFeed.MixerAppliedSimulationSeconds||Recovery.AutomaticMixSeconds+1e-12<Sequential.AdditiveDelaySeconds)){
  RejectDownstream(Revision,TEXT("예약 개방 금지 · 작업자 혼합 시작/준비/예약 해석 시각 미충족"));return false;
 }
 Feed.OpeningRevision=Revision;Feed.StartedSimulationSeconds=Time;Feed.BaselineKg=State.TotalKg;
 Feed.State=EPlantTransferState::Moving;Feed.Reason=TEXT("혼합기로 투입 중");StableSince=-1;return true;
}
void FPlantSupplyABatch::ReceiverClosed(double Time,int64 Revision)
{
 if(Feed.OpeningRevision>0){Feed.CloseRevision=Revision;Feed.ClosedSimulationSeconds=Time;}
}
bool FPlantSupplyABatch::AdmitMixerStart(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision)
{
 Observe(P,Time);
 auto& F=AdditiveScheduled()?InitialFeed:Feed;
 const bool CohortReady=AdditiveScheduled()?
  ((Sequential.AdditiveReady||RecoveryValid())&&Sequential.RegularsInMixer()):
  State.MixerCount==State.TotalCount;
 if(!State.Valid||CaptureRevision<=0||State.CaptureRevision!=CaptureRevision||(State.TotalCount<=0&&!State.ExcludedCount)||
    !CohortReady||State.ForeignCount||State.UnknownCount||F.State!=EPlantTransferState::Complete||
    F.CloseRevision<=F.OpeningRevision||F.ClosedSimulationSeconds<0){
  RejectDownstream(Revision,TEXT("혼합 시작 직전 전량 도착·수취 출구 실제 닫힘/첨가제 준비 확인 불가"));return false;}
 F.MixerStartRevision=Revision;F.MixerStartSimulationSeconds=Time;return true;
}
void FPlantSupplyABatch::MixerApplied(double Time,int64 Revision,double RPM)
{
 auto& F=AdditiveScheduled()?InitialFeed:Feed;
 if(Revision==F.MixerStartRevision&&Revision>0&&RPM>0&&F.MixerAppliedRevision!=Revision){
  F.MixerAppliedRevision=Revision;F.MixerAppliedSimulationSeconds=Time;F.AppliedRPM=RPM;}
}

void FPlantSupplyABatch::ResetSupplyClosure()
{
 WeighingReport().Outlet=FPlantDoseGateReport();
 State.SupplyCloseRequestedRevision=State.SupplyClosedRevision=0;
 State.SupplyCloseRequestedSeconds=State.SupplyClosedSeconds=-1;
 State.ClosedPassedKg=State.CloseRequestedPassedKg=State.ClosingExtraKg=0;
 CloseRequestedIds.Reset();
 ClosedPassedIds.Reset();
}
void FPlantSupplyABatch::SupplyCloseRequested(const std::vector<powder::Grain>& P,double Time,int64 Revision)
{
 if(State.CaptureRevision<=0||State.SupplyCloseRequestedRevision>0)return;
 Observe(P,Time);if(!State.Valid)return;
 State.SupplyCloseRequestedRevision=Revision;State.SupplyCloseRequestedSeconds=Time;
 State.CloseRequestedWeighingKg=0;
 for(int32 Id:WeighingIds)State.CloseRequestedWeighingKg+=Mass.ForId(Id);
 CloseRequestedIds=Recovery.Materials[ActiveSupplier()].PassedIds;
 State.CloseRequestedPassedKg=0;
 for(int32 Id:CloseRequestedIds)State.CloseRequestedPassedKg+=Mass.ForId(Id);
 State.CloseRequestedConnectorKg=State.CloseRequestedPassedKg-State.CloseRequestedWeighingKg;
 const TSet<int32> InWH(WeighingIds);
 TArray<int32> InTransit;
 for(int32 Id:CloseRequestedIds)if(!InWH.Contains(Id))InTransit.Add(Id);
 const auto FormatId=[](int32 Id){return FString::FromInt(Id);};
 UE_LOG(LogTemp,Display,TEXT("V101_REQUEST_INVENTORY capture=%lld source=%d sim=%.9f wh_ids=[%s] wh_kg=%.12g in_flight_ids=[%s] in_flight_kg=%.12g"),
  State.CaptureRevision,ActiveSupplier(),Time,*FString::JoinBy(WeighingIds,TEXT(","),FormatId),State.CloseRequestedWeighingKg,
  *FString::JoinBy(InTransit,TEXT(","),FormatId),State.CloseRequestedConnectorKg);
}
void FPlantSupplyABatch::SupplyClosed(const std::vector<powder::Grain>& P,double Time,int64 Revision)
{
 if(State.SupplyCloseRequestedRevision<=0||State.SupplyClosedRevision>0)return;
 Observe(P,Time);if(!State.Valid)return;
 State.SupplyClosedRevision=Revision;State.SupplyClosedSeconds=Time;
 State.ClosedWeighingKg=0;
 for(int32 Id:WeighingIds)State.ClosedWeighingKg+=Mass.ForId(Id);
 ClosedPassedIds=Recovery.Materials[ActiveSupplier()].PassedIds;
 State.ClosedPassedKg=0;
 for(int32 Id:ClosedPassedIds)State.ClosedPassedKg+=Mass.ForId(Id);
 State.ClosedConnectorKg=State.ClosedPassedKg-State.ClosedWeighingKg;
 const TSet<int32> AtClosure(ClosedPassedIds);
 for(int32 Id:CloseRequestedIds)if(!Mass.Excluded(Id)&&!AtClosure.Contains(Id)){
  State.Valid=false;State.Error=FString::Printf(TEXT("공급 밸브 닫힘 중 통과 입자 ID %d 누락 또는 역류"),Id);return;
 }
 State.ClosingExtraKg=State.ClosedPassedKg-State.CloseRequestedPassedKg;
 const TSet<int32> AtRequest(CloseRequestedIds);
 TArray<int32> Extra;
 for(int32 Id:ClosedPassedIds)if(!AtRequest.Contains(Id))Extra.Add(Id);
 WeighingReport().Outlet.Closed(Time,Extra.Num(),State.ClosingExtraKg);
 UE_LOG(LogTemp,Display,TEXT("V101_SEATED capture=%lld source=%d sim=%.9f extra_ids=[%s] extra_kg=%.12g wh_count=%d connector_count=%d"),
  State.CaptureRevision,ActiveSupplier(),Time,*FString::JoinBy(Extra,TEXT(","),[](int32 Id){return FString::FromInt(Id);}),State.ClosingExtraKg,State.WeighingCount,State.ConnectorCount);
 UE_LOG(LogTemp,Display,TEXT("DOSE_GATE supplier=%d capture=%lld request_s=%.9f request_kg=%.12g closed_s=%.9f closed_kg=%.12g extra_count=%d extra_kg=%.12g"),
  ActiveSupplier(),State.CaptureRevision,State.SupplyCloseRequestedSeconds,State.CloseRequestedPassedKg,Time,State.ClosedPassedKg,
  ClosedPassedIds.Num()-CloseRequestedIds.Num(),State.ClosingExtraKg);
}
void FPlantSupplyABatch::RejectDose(int64 Revision,const FString& Reason,double DecisionTime)
{
 if(Sequential.Materials.IsValidIndex(ActiveSupplier())&&State.CaptureRevision>0&&!State.DoseFinalized){
  auto& Report=WeighingReport();
  if(!Report.Rejected&&(!State.Valid||Report.Seconds!=State.ObservedSimulationSeconds))Report.ArrivedCount=INDEX_NONE;
  if(!Report.Rejected){Report.DecisionSeconds=DecisionTime>=0?DecisionTime:State.ObservedSimulationSeconds;Report.DecisionReason=Reason;
   if(!State.Valid||Report.Seconds!=Report.DecisionSeconds)Report.HopperParticles=INDEX_NONE;
  }
  Report.Rejected=true;
 }
 State.DoseRejectedRevision=Revision;State.DoseReason=Reason;
}
bool FPlantSupplyABatch::FinalizeDose(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,double TargetKg,double ToleranceKg,bool FullStock,int32 RequiredCount)
{
 if(Revision>0&&State.DoseFinalizeRevision==Revision)return State.DoseFinalized;
 if(Revision>0&&State.DoseRejectedRevision==Revision)return false;
 Observe(P,Time);
 FString Why=PlantDose::Validate(TargetKg,ToleranceKg,Mass.ForSource(Sequential.ActiveSupplier),State.InitialKg);
 if(Revision>0&&State.CaptureRevision==CaptureRevision&&State.Valid&&(State.ForeignCount||!Recovery.ForeignIds.IsEmpty())){
  RejectDose(Revision,TEXT("다른 공급원의 원료 유입 기록 · 계량 확정 차단"));return false;
 }
 for (int32 Id=0; PoweredValves && Id<Labels.Num(); ++Id)
  if (!Mass.Excluded(Id)&&Preparation.Passage(Id)==FPlantFeedPreparation::EPassage::Observing) {
   RejectDose(Revision,TEXT("공급 밸브 통과 여부 관찰 중 · 최종 계량 보류"));return false;
  }
 TArray<int32> Admitted;
 for(int32 Id:ClosedPassedIds){
  if(Mass.Excluded(Id))continue;
  if(Id<0||size_t(Id)>=P.size()){RejectDose(Revision,TEXT("계량 입자 위치 미확인"));return false;}
  const auto& Pos=P[Id];
  if(!Preparation.HeldBeforeInlet(Preparation.SupplyPath(Pos,Id),Pos,Id))Admitted.Add(Id);
 }
 if(!State.Valid||CaptureRevision<=0||State.CaptureRevision!=CaptureRevision||Revision<=0||State.DoseFinalized||State.UnknownCount||
    (PoweredValves&&(State.SupplyClosedRevision<=0||WeighingIds!=Admitted))||
    State.ConnectorCount||State.PipeCount||State.ReceiverCount||State.MixerCount||State.MixerConnectorCount||State.WeighingCount<=0||
    State.SourceCount+State.WeighingCount!=State.TotalCount||State.WeighingStableSeconds<Criteria.StableSimulationSeconds||!Why.IsEmpty()){
  RejectDose(Revision,TEXT("최종 계량의 배치·공급 잔류·동일 입자 안정 조건 미확인: ")+Why);return false;}
 State.DoseTargetKg=TargetKg;State.DoseToleranceKg=ToleranceKg;State.DoseFinalKg=0;
 for(int32 Id:WeighingIds)State.DoseFinalKg+=Mass.ForId(Id);
 State.DoseFinalSimulationSeconds=Time;
 if(FullStock){
  // The captured cohort is the target. Its measured mass is the sum above.
  if(State.SourceCount!=0||WeighingIds.Num()!=State.TotalCount){
   RejectDose(Revision,TEXT("전량 계량분의 마지막 입자 도착 미확인"));return false;
  }
 }
 const bool OutsideTolerance=RequiredCount>0?WeighingIds.Num()!=RequiredCount:
     FMath::Abs(State.DoseFinalKg-TargetKg)>ToleranceKg+1e-12;
 const FString Verdict=!FullStock&&OutsideTolerance?
     TEXT("허용 범위 밖 · 실측량으로 계량 확정"):TEXT("작업자 계량 확정");
 SelectedDose.Init(0,IsA.Num());for(int32 I:WeighingIds)SelectedDose[I]=1;
 State.TotalCount=WeighingIds.Num();State.TotalKg=State.DoseFinalKg;State.DoseFinalized=true;State.DoseFinalizeRevision=Revision;
 auto& Material=Sequential.Materials[Sequential.ActiveSupplier];
 if(Material.Weighing.Rejected){
  Material.Weighing.HopperParticles=0;Material.Weighing.HopperKg=0;
  for(int32 Id=0;Id<int32(P.size());++Id)if(!Mass.Excluded(Id)&&Mass.Classify(P[Id])==EPlantMassRegion::Weighing){
   ++Material.Weighing.HopperParticles;Material.Weighing.HopperKg+=Mass.ForId(Id);
  }
  Material.Weighing.DepartedLocations.Reset();
 }
 Material.Weighing.EverArrived=SeenInWeigher.Num();Material.Weighing.EverKg=SeenKg;
 Material.Weighing.ArrivedCount=WeighingIds.Num();Material.Weighing.ArrivedKg=State.DoseFinalKg;
 Material.Weighing.Capture=CaptureRevision;Material.Weighing.Seconds=Time;Material.Weighing.Rejected=false;Material.Weighing.DecisionSeconds=Time;Material.Weighing.DecisionReason=Verdict;
 Material.TargetKg=TargetKg;Material.ToleranceKg=ToleranceKg;Material.FinalKg=State.DoseFinalKg;Material.FinalSimulationSeconds=Time;
 Cohorts[Sequential.ActiveSupplier]=SelectedDose;
 State.DoseReason=Verdict;
 Observe(P,Time);return State.Valid;
}

bool FPlantSupplyABatch::Transition(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,bool Combine,int32 Supplier)
{
 if(Revision>0&&Sequential.TransitionRevision==Revision)return true;
 if(Revision>0&&Sequential.RejectedRevision==Revision)return false;
 Observe(P,Time);
 if(!State.Valid||Revision<=0||CaptureRevision<=0||State.CaptureRevision!=CaptureRevision||!State.DoseFinalized||
    (State.TotalCount<=0&&!State.ExcludedCount)||State.ReceiverCount!=State.TotalCount||State.ForeignCount||State.UnknownCount||
    Sequential.Combined||!Recovery.ForeignIds.IsEmpty()){
  RejectTransition(Revision,TEXT("원료 전환/합산 직전 확정 입자 전량 수취·공용 경로 비움 미확인"));return false;}
 if(!Combine&&(!Sequential.Materials.IsValidIndex(Supplier)||!Cohorts[Supplier].IsEmpty()||
    Sequential.Materials[Supplier].InitialCount<=0||Sequential.Materials[Supplier].SourceCount!=Sequential.Materials[Supplier].AvailableCount())){
  RejectTransition(Revision,TEXT("다음 원료 상류 재고 또는 중복 공급 확인 필요"));return false;
 }
 Sequential.Materials[Sequential.ActiveSupplier].ReceiverCompleteSeconds=Time;
 if(!Combine)SelectSource(Supplier);
 else{
  int32 Count=0;double Kg=0;
  for(const auto& Material:Sequential.Materials){
   if(Material.SelectedCount!=Material.ReceiverCount){RejectTransition(Revision,TEXT("선행 계량분 수취 보관 불일치"));return false;}
   Count+=Material.SelectedCount;Kg+=Material.SelectedCount*Mass.ForSource(&Material-Sequential.Materials.GetData());
  }
  Sequential.Combined=true;SelectedDose.Init(0,Labels.Num());IsA.Init(0,Labels.Num());
  for(int32 I=0;I<Labels.Num();++I){
   int32 Label=Labels[I];if(!Sequential.Materials.IsValidIndex(Label)||Cohorts[Label].IsEmpty())continue;
   IsA[I]=1;SelectedDose[I]=Cohorts[Label][I];
  }
  State.TotalCount=Count;State.TotalKg=State.DoseFinalKg=Kg;
 }
 State.CaptureRevision=Revision;State.CapturedSimulationSeconds=Time;WeighingIds.Empty();WeighingStableSince=-1;
 Sequential.TransitionRevision=Revision;Sequential.Reason=Combine?TEXT("선행 계량분 합산 · 전량 수취 확인"):TEXT("수취 보관 확인 · 다음 공급원 확정");
 Observe(P,Time);return State.Valid&&State.ForeignCount==0&&State.UnknownCount==0;
}

bool FPlantSupplyABatch::BeginAdditive(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,bool Scheduled,double Delay,int32 Supplier)
{
 if(Revision>0&&Sequential.TransitionRevision==Revision)return Sequential.AdditiveActive;
 if(Revision>0&&Sequential.RejectedRevision==Revision)return false;
 Observe(P,Time);
 if(!State.Valid||Revision<=0||State.CaptureRevision!=CaptureRevision||CaptureRevision<=0||
    !Sequential.Combined||Sequential.AdditiveActive||State.MixerCount!=State.TotalCount||(State.TotalCount<=0&&!State.ExcludedCount)||
    State.ForeignCount||State.UnknownCount||Feed.State!=EPlantTransferState::Complete||
    Feed.CloseRevision<=Feed.OpeningRevision||Feed.ClosedSimulationSeconds<0||
    !Sequential.Materials.IsValidIndex(Supplier)||!Cohorts[Supplier].IsEmpty()||Sequential.Materials[Supplier].InitialCount<=0||Sequential.Materials[Supplier].SourceCount!=Sequential.Materials[Supplier].AvailableCount()||
    !FMath::IsFinite(Delay)||Delay<0){
  RejectTransition(Revision,TEXT("첨가제 준비 시작 금지 · 일반 원료 전량 도착/수취 닫힘/첨가제 초기 재고 미확인"));return false;
 }
 InitialFeed=Feed;
 SelectSource(Supplier);Sequential.AdditiveActive=true;Sequential.AdditiveScheduled=Scheduled;Sequential.AdditiveDelaySeconds=Delay;

 ExistingMixer.Init(0,Labels.Num());UnexpectedSeen.Init(0,Labels.Num());int32 Existing=0;
 for(int32 I=0;I<Labels.Num();++I)if(!IsA[I]&&Geometry.Classify(P[I])==EPlantMixerRegion::Mixer){ExistingMixer[I]=1;++Existing;}

 State.InitialKg=State.TotalKg=State.TotalCount*Mass.ForSource(Sequential.ActiveSupplier);State.InitialMixerCount=Existing;
 State.CaptureRevision=Revision;State.CapturedSimulationSeconds=Time;
 Feed=FPlantMixerFeedSnapshot();Feed.Supported=true;for(int32 I=0;I<ExistingMixer.Num();++I)if(ExistingMixer[I])Feed.InitialMixerKg+=Mass.ForId(I);StableSince=-1;
 WeighingIds.Empty();WeighingStableSince=-1;
 Sequential.TransitionRevision=Revision;Sequential.Reason=TEXT("일반 원료 혼합기 보관 · 첨가제 초기 입자 확정");
 Observe(P,Time);return State.Valid&&State.ForeignCount==0&&State.UnknownCount==0;
}
void FPlantSupplyABatch::ObserveAdditiveReady(double Time,bool ClosedAndVented)
{
 if(!Sequential.AdditiveActive)return;
 const bool Ready=ClosedAndVented&&State.Valid&&State.DoseFinalized&&(State.TotalCount>0||State.ExcludedCount)&&
  State.ReceiverCount==State.TotalCount&&State.UnknownCount==0&&State.ForeignCount==0&&Feed.OpeningRevision==0&&
  Sequential.RegularsInMixer();
 if(Ready&&!Sequential.AdditiveReady){ReadyMixSeconds=Recovery.AutomaticMixSeconds;Sequential.AdditiveReadySeconds=Time;Sequential.Materials[Sequential.ActiveSupplier].ReceiverCompleteSeconds=Time;Sequential.Additive=Sequential.Materials[Sequential.ActiveSupplier];}
 if(!Ready&&Feed.OpeningRevision==0)Sequential.AdditiveReadySeconds=-1;
 Sequential.AdditiveReady=Ready;
}
