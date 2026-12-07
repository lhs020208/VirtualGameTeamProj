#include "PlantInletDose.h"
#include <cmath>

namespace {
FString Ids(const TArray<int32>& Values)
{
    return FString::JoinBy(Values,TEXT(","),[](int32 Id){return FString::FromInt(Id);});
}

// Conservative local forecast. The witness is below the entire swept disc. Only a
// descending grain in the straight inlet bore is eligible. Test both walls of the
// available gap throughout its projected trip; give no credit for forward purge
// thrust once closure starts. Reverse flow still opposes the particle.
bool ClearsClosingDisc(const FVector3d& P,const FVector3d& V,double R,double Disc,double Bore,double Half,
    const powder::PlantActuatorState& Motor,const powder::PlantActuatorSettings& Drive,
    double Flow,double AvailablePa,double Density,double Delay)
{
    if(V.Z>=0||P.Z>2*Bore+R||Motor.power_fraction<=0||Motor.tripped||Drive.travel_seconds<=0)return false;
    const double Distance=P.Z+FMath::Sqrt(Disc*Disc+Half*Half)+R;
    if(Distance<=0)return false;
    const double Air=Flow/(UE_DOUBLE_PI*Bore*Bore);
    if(!FMath::IsFinite(Air)||!FMath::IsFinite(AvailablePa)||Flow*AvailablePa<0)return false;
    const double Relative=V.Length()+FMath::Abs(Air);
    const double Re=1.2*(2*R)*Relative/1.81e-5;
    const double CdRe=Re<1000?24*(1+.15*FMath::Pow(Re,.687)):.44*Re;
    const double Beta=3*1.81e-5*CdRe/(16*Density*R*R);
    // Linear drag bound with the current maximum slip, no gravity assistance.
    // Positive carrier velocity is discarded; reverse carrier acceleration is
    // conservatively held over the crossing. Iterate only out to the closing stroke.
    const double Speed=UE_DOUBLE_HALF_PI/Drive.travel_seconds;
    const double Limit=Motor.angle_rad/Speed;
    if(!(Limit>0)||!(Beta>0))return false;
    auto Travel=[&](double T){
        return (-V.Z)*(-std::expm1(-Beta*T))/Beta+FMath::Min(0.,Air)*T;
    };
    // Travel is monotone up to the instant when opposing drag arrests the grain.
    double Hi=Limit;
    if(Air<0){if(-V.Z<=-Air)return false;Hi=FMath::Min(Hi,std::log((-V.Z)/(-Air))/Beta);}
    if(Travel(Hi)<Distance)return false;
    double Lo=0;
    for(int I=0;I<16;++I){const double Mid=.5*(Lo+Hi);if(Travel(Mid)>=Distance)Hi=Mid;else Lo=Mid;}
    // Fastest nominal closing motion is the conservative (smallest) available opening.
    const double Angle=FMath::Clamp(double(Motor.angle_rad)+FMath::Min(0.,double(Motor.omega_rad_s))*Delay-
        FMath::Max(Speed,-double(Motor.omega_rad_s))*Hi,0.,UE_DOUBLE_HALF_PI);
    const FVector3d End=P+Hi*V;
    if(P.Y*End.Y<=0||FMath::Max(FMath::Square(P.X)+FMath::Square(P.Y),
        FMath::Square(End.X)+FMath::Square(End.Y))>FMath::Square(Bore-R)||Bore<=R)return false;
    const double MinX=P.X*End.X<=0?0.:FMath::Min(FMath::Abs(P.X),FMath::Abs(End.X));
    // Expand the finite cylinder for the grain; both sides use the solver's shaft coordinates.
    const double X=FMath::Max(0.,MinX-R);
    const double Chord=FMath::Sqrt(FMath::Max(0.,Disc*Disc-X*X));
    return FMath::Min(FMath::Abs(P.Y),FMath::Abs(End.Y))>Chord*FMath::Cos(Angle)+Half+R;
}
}

void FPlantInletDose::Sync(const FPlantInletDoseTarget& Target,int64 Connection,int64 RecoveryTicket)
{
    if(Scope.Capture==Target.Capture&&Scope.Supplier==Target.Supplier&&ConnectionId==Connection&&Ticket==RecoveryTicket)return;
    *this=FPlantInletDose();Scope=Target;ConnectionId=Connection;Ticket=RecoveryTicket;
}

void FPlantInletDose::Observe(const powder::GranularConfig& C,int Gate,double Q,const powder::PlantPressureState& Pressure,
    const powder::PlantActuatorState& Supply,const powder::PlantActuatorState& Inlet,const powder::PlantWeighingLoad& Load,
    double Now,FPlantSupplyABatch& Batch,const FPlantTransferTelemetry& Mass,const FPlantFeedPreparation& Prep,
    const FPlantTransferSettings& Criteria,const std::vector<powder::Grain>& Points,
    const std::vector<powder::Grain>& V,bool MayClose,bool TraceSupplyClose)
{
    const auto& B=Batch.Snapshot();const int32 I=Scope.Supplier;
    LoadReady=false;
    if(Fault||!Current(B.CaptureRevision,Batch.ActiveSupplier()))return;
    auto& Report=Batch.WeighingReport();
    if(!B.DoseFinalized&&!Report.Rejected)Report.AwaitingStability=false;
    if(!B.Valid||B.UnknownCount||B.ForeignCount||!Batch.Recovery.ForeignIds.IsEmpty()||
        !Batch.Recovery.Materials.IsValidIndex(I)||Points.size()!=C.count||V.size()!=Points.size()){
        Reason=TEXT("V102 입자 위치·공급원 미확인");StableSince=-1;return;
    }
    if(!Load.supported||Inlet.tripped||Supply.tripped){
        Fault=true;
        Reason=!Load.supported?TEXT("WH-101 가상 로드셀 미지원 · 자동 확정 보류"):TEXT("공급 출구 또는 WH-101 입구 과부하 · 실제 끝 위치 미확인");
        return;
    }
    if(ArmedSeconds<0)ArmedSeconds=Now;
    const auto& G=C.plant_data[Gate];const auto& D=C.plant_data[int(C.plant_data[5].x)+2*int(C.plant_data[5].y)+I];
    const double Yaw=C.plant_data[Gate+1].w, Co=FMath::Cos(Yaw), Si=FMath::Sin(Yaw);
    const auto Local=[&](double X,double Y,double Z){return FVector3d(Co*X+Si*Y,-Si*X+Co*Y,Z);};
    const double SupplyPa=Pressure.applied.source(I), WHPa=Pressure.applied.weighing;
    const double DrivingPa=Pressure.purge.enabled&&Pressure.purge.supplier==unsigned(I)?Pressure.purge.gauge_pa:SupplyPa;
    const auto& Sent=Batch.Recovery.Materials[I].PassedIds;
    TArray<int32> Passed,Settled,Falling,Expected;
    double SettledKg=0,FallingKg=0,ExpectedKg=0,BodyKg=0;
    int32 BodyCount=0,PreviousIndex=0;
    for(int32 Id:Sent){
        if(Id<0||size_t(Id)>=Points.size()){Fault=true;Reason=TEXT("V101 통과 ID 범위 오류");return;}
        const auto& P=Points[Id];const auto& Vel=V[Id];const double Kg=Mass.ForId(Id);
        const double R=C.plant_particle_radii.empty()?C.radius:C.plant_particle_radii[Id];
        const FVector3d Pos(P.x,P.y,P.z),Offset=Local(double(P.x)-G.x,double(P.y)-G.y,double(P.z)-G.z);
        const FVector3d Speed=Local(Vel.x,Vel.y,Vel.z);
        if(Offset.ContainsNaN()||Speed.ContainsNaN()||!(Kg>0)||!(R>0)){Fault=true;Reason=TEXT("V102 입자 좌표·속도·질량 미확인");return;}
        const bool Inside=Mass.Classify(P)==EPlantMassRegion::Weighing;
        // V102 discharges vertically into its own downstream neck. Only accept
        // this source's connected tube or a WH resident with prior V101 proof.
        const bool InBranch=!Inside&&Prep.SupplyPath(P,Id)==I;
        const double LowerFace=Inlet.closed()?double(D.x):std::hypot(double(G.w),double(D.x));
        while(PreviousIndex<PreviousPassed.Num()&&PreviousPassed[PreviousIndex]<Id)++PreviousIndex;
        const bool Crossed=PreviousIndex<PreviousPassed.Num()&&PreviousPassed[PreviousIndex]==Id;
        // A downstream tube may turn outside the vertical footprint. Require the
        // footprint for new crossings, then follow the ID through the connected tube.
        const bool Below=Offset.Z < -LowerFace-R&&InBranch&&
            (Crossed||Offset.X*Offset.X+Offset.Y*Offset.Y<=FMath::Square(double(D.y)+R));
        if(Inside||Below){
            Passed.Add(Id);
            if(Inside){
                ++BodyCount;BodyKg+=Kg;
                auto* Rest=Residence.Find(Id);
                if(!Rest||FVector3d::DistSquared(Rest->Anchor,Pos)>R*R){
                    Residence.Add(Id,FResidence{Pos,Now});Rest=Residence.Find(Id);
                }
                if(Now-Rest->Since>=Criteria.StableSimulationSeconds&&Speed.Length()*Criteria.StableSimulationSeconds<=R){
                    Settled.Add(Id);SettledKg+=Kg;continue;
                }
            }else Residence.Remove(Id);
            Falling.Add(Id);FallingKg+=Kg;
        }else{
            Residence.Remove(Id);
            if(InBranch&&ClearsClosingDisc(Offset,Speed,R,G.w,D.y,D.x,Inlet,C.wh_inlet_valve,
                Q,DrivingPa-WHPa,C.plant_data[1].w,16.*C.dt)){Expected.Add(Id);ExpectedKg+=Kg;}
        }
    }
    if(TraceSupplyClose){
        UE_LOG(LogTemp,Display,TEXT("V101_INLET_INVENTORY capture=%lld source=%d sim=%.9f supported_ids=[%s] supported_kg=%.12g falling_ids=[%s] falling_kg=%.12g v102_passed_ids=[%s]"),
            Scope.Capture,I,Now,*Ids(Settled),SettledKg,*Ids(Falling),FallingKg,*Ids(Passed));
    }
    // Both lists follow the source ledger's sorted ID order.
    int32 Cursor=0;
    for(int32 Id:PreviousPassed){
        while(Cursor<Passed.Num()&&Passed[Cursor]<Id)++Cursor;
        if(Cursor==Passed.Num()||Passed[Cursor]!=Id){
            Fault=true;Reason=FString::Printf(TEXT("V102 하류 통과 ID %d와 현재 위치 불일치"),Id);return;
        }
    }
    PreviousPassed=Passed;
    if(Closing&&Inlet.closed()&&!LoggedSeat){
        TArray<int32> Extra;double Kg=0;TSet<int32> Before(AtRequest);
        for(int32 Id:Passed)if(!Before.Contains(Id)){Extra.Add(Id);Kg+=Mass.ForId(Id);}
        UE_LOG(LogTemp,Display,TEXT("V102_SEATED capture=%lld source=%d sim=%.9f extra_ids=[%s] extra_kg=%.12g remaining_before_inlet=%d wh_count=%d wh_kg=%.12g"),
            Scope.Capture,I,Now,*Ids(Extra),Kg,Sent.Num()-Passed.Num(),BodyCount,BodyKg);
        Report.Inlet.Closed(Now,Extra.Num(),Kg);
        LoggedSeat=true;
        if(Passed.Num()!=Sent.Num()){
            Fault=true;Reason=FString::Printf(TEXT("V102%c 실제 닫힘 · 입구 상류 %d개 잔류 · 정지 후 위치 확인"),TCHAR('A'+I),Sent.Num()-Passed.Num());return;
        }
    }
    const bool Paired=Load.supported&&Load.valid&&Load.sample_seconds==Now&&Load.window_seconds>0;
    if(Paired&&!B.DoseFinalized&&!Report.Rejected){Report.LoadSeconds=Now;Report.LoadKg=Load.kg;}
    const bool Consistent=Paired&&FMath::Abs(Load.kg-SettledKg)<=Criteria.MassErrorKg;
    const bool Isolated=Supply.closed()&&!Supply.tripped&&(B.SupplyClosedSeconds>=ArmedSeconds||Scope.ResumeIsolated);
    const bool AllArrived=BodyCount==Sent.Num()&&BodyCount>0&&B.WeighingCount==BodyCount&&!B.ConnectorCount;
    const bool MatchesTarget=Scope.FullStock?BodyCount==B.InitialCount:
        Scope.Count>0?BodyCount==Scope.Count:FMath::Abs(BodyKg-Scope.Kg)<=Scope.ToleranceKg+1.e-12;
    if(Isolated&&BodyCount==Sent.Num()&&!B.ConnectorCount&&!MatchesTarget){
        Fault=true;Reason=FString::Printf(TEXT("실제 WH-101 계량 목표 이탈 · %d개 / %.9f g · 목표 %d개 / %.9f g"),
            BodyCount,BodyKg*1000,Scope.FullStock?B.InitialCount:Scope.Count,(Scope.FullStock?B.InitialKg:Scope.Kg)*1000);
        Report.DecisionSeconds=Now;Report.DecisionReason=Reason;
        if(Report.Seconds!=Now)Report.HopperParticles=INDEX_NONE;
        Report.Rejected=true;Report.Capture=Scope.Capture;Report.Seconds=Now;Report.ArrivedCount=BodyCount;Report.ArrivedKg=BodyKg;
        UE_LOG(LogTemp,Warning,TEXT("V102_TARGET_MISS capture=%lld source=%d sim=%.9f ids=[%s] %s"),Scope.Capture,I,Now,*Ids(Passed),*Reason);
        return;
    }
    if(!Load.valid||!FMath::IsFinite(Load.kg))StableSince=-1;
    if(Paired){
        // Require consecutive reaction windows on the same uninterrupted solver clock.
        if(PairedTime>=0&&FMath::Abs((Now-Load.window_seconds)-PairedTime)>double(C.dt)*.5)StableSince=-1;
        const bool Stable=Consistent&&Isolated&&AllArrived&&Inlet.closed()&&!Inlet.tripped&&Falling.IsEmpty()&&MatchesTarget;
        if(!Stable||StableSet!=B.WeighingSetRevision||FMath::Abs(Load.kg-LastLoad)>Criteria.MassErrorKg)StableSince=-1;
        if(Stable&&StableSince<0)StableSince=Now;
        StableSet=B.WeighingSetRevision;LastLoad=Load.kg;PairedTime=Now;
    }
    LoadReady=StableSince>=0&&AllArrived&&MatchesTarget&&StableSet==B.WeighingSetRevision&&
        PairedTime-StableSince>=Criteria.StableSimulationSeconds&&Falling.IsEmpty()&&Inlet.closed()&&!Inlet.tripped&&Isolated;
    if(!B.DoseFinalized&&!Report.Rejected)Report.AwaitingStability=AllArrived&&MatchesTarget&&!LoadReady;
    if(Paired||PairedTime<0){
        Reason=!Paired?TEXT("로드셀·입자 동일 해석 시각 표본 대기"):!Consistent?TEXT("접촉 하중과 WH-101 안정 입자 질량 대조 중"):
            !AllArrived?TEXT("V102 하류 통과·WH-101 도착 대기"):TEXT("WH-101 로드셀 안정 확인 중");
    }
    if(Paired&&(!LastSupplyPa.IsSet()||SupplyPa!=LastSupplyPa.GetValue()||WHPa!=LastWHPa||DrivingPa!=LastDrivingPa)){
        UE_LOG(LogTemp,Display,TEXT("V102_BOUNDARY capture=%lld source=%d sim=%.9f supply_pa=%.9g wh_pa=%.9g drive_pa=%.9g q=%.12g supported_kg=%.12g falling_ids=[%s] predicted_ids=[%s] predicted_kg=%.12g"),
            Scope.Capture,I,Now,SupplyPa,WHPa,DrivingPa,Q,Load.kg,*Ids(Falling),*Ids(Expected),ExpectedKg);
        LastSupplyPa=SupplyPa;LastWHPa=WHPa;LastDrivingPa=DrivingPa;
    }
    const int32 CommitCount=Passed.Num()+Expected.Num();
    const bool ForecastMatches=Scope.FullStock?Passed.Num()==B.InitialCount:Scope.Count>0?CommitCount==Scope.Count:
        // Only credit supported mass once its actual IDs agree with the tared reading.
        FMath::Abs(SettledKg+FallingKg+ExpectedKg-Scope.Kg)<=Scope.ToleranceKg+1.e-12;
    // When every committed ID is already physically below the inlet, seating the
    // motor cannot trap a target. Vent and wait for a fresh stable load before sealing the dose.
    const bool AllBelow=Sent.Num()>0&&Passed.Num()==Sent.Num();
    if(!Closing&&MayClose&&Isolated&&Inlet.open()&&!Inlet.tripped&&Inlet.normal_n==0&&
        (Consistent||AllBelow)&&Sent.Num()>0&&CommitCount==Sent.Num()&&ForecastMatches){
        Closing=true;AtRequest=Passed;
        Report.Inlet.Requested(Now,FMath::RadiansToDegrees(Inlet.angle_rad),Expected.Num(),ExpectedKg);
        UE_LOG(LogTemp,Display,TEXT("V102_CLOSE capture=%lld source=%d sim=%.9f v101_deg=%.6f v102_deg=%.6f load_kg=%.12g load_s=%.9f load_paired=%d load_agrees=%d all_below=%d supported_ids=[%s] falling_ids=[%s] falling_kg=%.12g passed_ids=[%s] expected_extra_ids=[%s] expected_extra_kg=%.12g supply_pa=%.9g wh_pa=%.9g drive_pa=%.9g q=%.12g"),
            Scope.Capture,I,Now,FMath::RadiansToDegrees(Supply.angle_rad),FMath::RadiansToDegrees(Inlet.angle_rad),Load.kg,Load.sample_seconds,Paired,Consistent,AllBelow,
            *Ids(Settled),*Ids(Falling),FallingKg,*Ids(Passed),*Ids(Expected),ExpectedKg,SupplyPa,WHPa,DrivingPa,Q);
    }
    if(Paired&&LoadReady&&LastReport<0){LastReport=Now;UE_LOG(LogTemp,Display,TEXT("V102_STABLE capture=%lld source=%d sim=%.9f load_kg=%.12g wh_ids=[%s] wh_kg=%.12g"),
        Scope.Capture,I,Now,Load.kg,*Ids(Settled),BodyKg);}
}
