#include "PlantInletDose.h"
#include <cmath>

namespace {
FString Ids(const TArray<int32>& Values)
{
    return FString::JoinBy(Values,TEXT(","),[](int32 Id){return FString::FromInt(Id);});
}

}

FPlantInletAperture FPlantInletAperture::ForSupplier(const powder::GranularConfig& C,int32 Supplier,int32 InletGate)
{
    FPlantInletAperture Result;
    // The charge loader records the nominal material radius per source, independently of foreign objects.
    const double Diameter=2.*C.plant_supplier_radii.at(Supplier);
    const double Disc=C.plant_data.at(InletGate).w;
    const auto& Dimensions=C.plant_data.at(int(C.plant_data[5].x)+2*int(C.plant_data[5].y)+Supplier);
    const double HalfThickness=Dimensions.x, Bore=Dimensions.y;
    const double MaxAngle=FMath::DegreesToRadians(MaxDegrees);
    // Along the open side of a butterfly disc, a vertical sphere needs one whole diameter of gap.
    const double MaxGap=Bore-Disc*std::cos(MaxAngle)-HalfThickness*std::sin(MaxAngle);
    Result.DiameterMm=Diameter*1000.;
    Result.MaxGapMm=MaxGap*1000.;
    if(!(Diameter>0 && Disc>0 && HalfThickness>0 && Bore>0 && MaxGap>Diameter+.00005))return Result;

    const double Sweep=std::hypot(Disc,HalfThickness);
    const double Tilt=std::atan2(HalfThickness,Disc);
    auto AngleForGap=[&](double Gap){
        const double Angle=Tilt+std::acos(FMath::Clamp((Bore-Gap)/Sweep,-1.,1.));
        return FMath::Clamp(FMath::RadiansToDegrees(Angle),0.,MaxDegrees);
    };
    // Leave extra width for approach away from the widest line. Near the bore limit
    // use a fraction of the available clearance, keeping both strokes attainable.
    const double Spare=MaxGap-Diameter;
    // A grain can roll around a tilted rim even when its vertical projection appears closed.
    // At the disc mid-plane its centre must clear Disc+r yet fit inside Bore-r.
    // Block that path even for a sphere 10% smaller, allowing for contact penetration.
    const double GuardRadius=.45*Diameter;
    Result.HoldDegrees=FMath::RadiansToDegrees(std::acos(FMath::Clamp((Bore-GuardRadius)/(Disc+GuardRadius),0.,1.)));
    Result.MinimumDegrees=FMath::Max(12.,AngleForGap(Diameter+FMath::Min(.12*Diameter,.5*Spare)));
    Result.BulkDegrees=FMath::Max(42.,AngleForGap(Diameter+FMath::Min(.40*Diameter,.85*Spare)));
    return Result;
}

double FPlantInletAperture::TrimLimit(double RemainingGrains) const
{
    return FMath::Min(BulkDegrees,MinimumDegrees+FMath::Clamp(.1*RemainingGrains,.25,3.));
}

void FPlantInletDose::Sync(const FPlantInletDoseTarget& Target,int64 Connection,int64 RecoveryTicket,
    const FPlantInletAperture& NewAperture,double TargetGrains,int32 InitialCount)
{
    if(Scope.Capture==Target.Capture&&Scope.Supplier==Target.Supplier&&ConnectionId==Connection&&Ticket==RecoveryTicket)return;
    *this=FPlantInletDose();Scope=Target;ConnectionId=Connection;Ticket=RecoveryTicket;
    if(Target.Capture<=0)return;
    Aperture=NewAperture;
    if(Aperture.MinimumDegrees<=0){
        Fault=true;Closing=true;
        Reason=FString::Printf(TEXT("V102%c 통과 여유 부족 · 장입 지름 %.2f mm / 최대 통로 폭 %.2f mm · 공급 중단"),
            TCHAR('A'+Target.Supplier),Aperture.DiameterMm,Aperture.MaxGapMm);
        return;
    }
    BulkDegrees=Aperture.BulkDegrees;
    const double RequestedGrains=Target.FullStock?InitialCount:TargetGrains;
    SmallDose=RequestedGrains>0&&RequestedGrains<=500.00001;
    if(SmallDose)
        BulkDegrees=FMath::Min(BulkDegrees,Aperture.MinimumDegrees+FMath::Clamp(.025*RequestedGrains,.25,1.));
    OpeningDegrees=BulkDegrees;
}

void FPlantInletDose::Observe(const powder::GranularConfig& C,int Gate,
    const powder::PlantActuatorState& Supply,const powder::PlantActuatorState& Inlet,const powder::PlantWeighingLoad& Sensor,
    double Now,FPlantSupplyABatch& Batch,const FPlantTransferTelemetry& Mass,const FPlantFeedPreparation& Prep,
    const FPlantTransferSettings& Criteria,const std::vector<powder::Grain>& Points,
    bool MayClose,bool TraceSupplyClose)
{
    const auto& B=Batch.Snapshot();const int32 I=Scope.Supplier;
    if(Fault||!Current(B.CaptureRevision,Batch.ActiveSupplier()))return;
    auto Load=Sensor;
    if(Mass.StrandedCount){
        for(int32 Id=0;Id<int32(Points.size());++Id)
            if(Mass.Excluded(Id)&&!Mass.Quarantined(Id)&&Mass.Classify(Points[Id])==EPlantMassRegion::Weighing)
                Load.kg-=Mass.ForId(Id);
        Load.kg=FMath::Max(0.,Load.kg);
    }
    auto& Report=Batch.WeighingReport();
    if(!B.DoseFinalized&&!Report.Rejected)Report.AwaitingStability=false;
    if(!B.Valid||B.ForeignCount||!Batch.Recovery.ForeignIds.IsEmpty()||
        !Batch.Recovery.Materials.IsValidIndex(I)||Points.size()!=C.count){
        Fault=true;LoadReady=false;Reason=TEXT("V102 입자 위치·공급원 미확인 · 계량 중단");return;
    }
    if(!Load.supported||Inlet.tripped||Supply.tripped){
        Fault=true;LoadReady=false;
        Reason=!Load.supported?TEXT("WH-101 가상 로드셀 미지원 · 자동 확정 보류"):TEXT("공급 출구 또는 WH-101 입구 과부하 · 실제 끝 위치 미확인");
        return;
    }
    if(ArmedSeconds<0)ArmedSeconds=Now;
    const auto& G=C.plant_data[Gate];const auto& D=C.plant_data[int(C.plant_data[5].x)+2*int(C.plant_data[5].y)+I];
    const double Yaw=C.plant_data[Gate+1].w, Co=FMath::Cos(Yaw), Si=FMath::Sin(Yaw);
    const auto Local=[&](double X,double Y,double Z){return FVector3d(Co*X+Si*Y,-Si*X+Co*Y,Z);};
    const auto& Sent=Batch.Recovery.Materials[I].PassedIds;
    TArray<int32> Passed,Body,Falling;
    double FallingKg=0,BodyKg=0;
    int32 BodyCount=0,PreviousIndex=0;
    bool InFlightAtDisc=false;
    const double SinAngle=std::sin(Inlet.angle_rad),CosAngle=std::cos(Inlet.angle_rad);
    for(int32 Id:Sent){
        if(Id<0||size_t(Id)>=Points.size()){Fault=true;Reason=TEXT("V101 통과 ID 범위 오류");return;}
        const auto& P=Points[Id];const double Kg=Mass.ForId(Id);
        const double R=C.plant_particle_radii.empty()?C.radius:C.plant_particle_radii[Id];
        const FVector3d Offset=Local(double(P.x)-G.x,double(P.y)-G.y,double(P.z)-G.z);
        if(Offset.ContainsNaN()||!(Kg>0)||!(R>0)){Fault=true;Reason=TEXT("V102 입자 좌표·속도·질량 미확인");return;}
        const bool Inside=Mass.Classify(P)==EPlantMassRegion::Weighing;
        // V102 discharges vertically into its own downstream neck. Only accept
        // this source's connected tube or a WH resident with prior V101 proof.
        const bool InBranch=!Inside&&Prep.SupplyPath(P,Id)==I;
        const double LowerFace=std::hypot(double(G.w),double(D.x));
        while(PreviousIndex<PreviousPassed.Num()&&PreviousPassed[PreviousIndex]<Id)++PreviousIndex;
        const bool Crossed=PreviousIndex<PreviousPassed.Num()&&PreviousPassed[PreviousIndex]==Id;
        // A downstream tube may turn outside the vertical footprint. Require the
        // footprint for new crossings, then follow the ID through the connected tube.
        const bool Below=Offset.Z < -LowerFace-R&&InBranch&&
            (Crossed||Offset.X*Offset.X+Offset.Y*Offset.Y<=FMath::Square(double(D.y)+R));
        // A moving grain can already be below the tilted disc, still inside its swept volume.
        // Stock resting on the feed side remains in the open connector ledger while holding.
        if(Holding&&InBranch&&std::abs(Offset.Z)<=LowerFace+R&&
           Offset.X*Offset.X+Offset.Y*Offset.Y<=FMath::Square(double(D.y)+R)&&
           Offset.Z*CosAngle-Offset.Y*SinAngle < -double(D.x))
            InFlightAtDisc=true;
        if(Inside||Below){
            Passed.Add(Id);
            if(Inside){
                ++BodyCount;BodyKg+=Kg;
                Body.Add(Id);continue;
            }
            Falling.Add(Id);FallingKg+=Kg;
        }
    }
    if(TraceSupplyClose){
        UE_LOG(LogTemp,Display,TEXT("V101_INLET_INVENTORY capture=%lld source=%d sim=%.9f wh_ids=[%s] wh_kg=%.12g falling_ids=[%s] falling_kg=%.12g v102_passed_ids=[%s]"),
            Scope.Capture,I,Now,*Ids(Body),BodyKg,*Ids(Falling),FallingKg,*Ids(Passed));
    }
    // Both lists follow the source ledger's sorted ID order.
    int32 Cursor=0;
    for(int32 Id:PreviousPassed){
        if(Mass.Excluded(Id))continue;
        while(Cursor<Passed.Num()&&Passed[Cursor]<Id)++Cursor;
        if(!B.UnknownCount&&(Cursor==Passed.Num()||Passed[Cursor]!=Id)){
            Fault=true;Reason=FString::Printf(TEXT("V102 하류 통과 ID %d와 현재 위치 불일치"),Id);return;
        }
    }
    if(!B.UnknownCount)PreviousPassed=Passed;
    if(Closing&&Inlet.closed()&&!LoggedSeat){
        TArray<int32> Extra;double Kg=0;TSet<int32> Before(AtRequest);
        for(int32 Id:Passed)if(!Before.Contains(Id)){Extra.Add(Id);Kg+=Mass.ForId(Id);}
        UE_LOG(LogTemp,Display,TEXT("V102_SEATED capture=%lld source=%d sim=%.9f extra_ids=[%s] extra_kg=%.12g remaining_before_inlet=%d wh_count=%d wh_kg=%.12g"),
            Scope.Capture,I,Now,*Ids(Extra),Kg,Sent.Num()-Passed.Num(),BodyCount,BodyKg);
        Report.Inlet.Closed(Now,Extra.Num(),Kg);
        LoggedSeat=true;
    }
    const bool Paired=Load.supported&&Load.valid&&Load.sample_seconds==Now&&Load.window_seconds>0&&FMath::IsFinite(Load.kg);
    const double GrainKg=Mass.ForSource(I);
    const double Goal=Scope.FullStock?B.TotalKg:Scope.Count>0?Scope.Count*GrainKg:Scope.Kg;
    const double Tolerance=Scope.FullStock||Scope.Count>0?0.:Scope.ToleranceKg;
    const double Band=.45*GrainKg; // Scale agreement must resolve less than half a grain.
    const bool AtTarget=Scope.FullStock?BodyCount==B.TotalCount:Scope.Count>0?BodyCount==Scope.Count:
        FMath::Abs(BodyKg-Goal)<=Tolerance+1.e-12;
    const bool TooMuch=Scope.FullStock?BodyCount>B.TotalCount:Scope.Count>0?BodyCount>Scope.Count:BodyKg>Goal+Tolerance+1.e-12;
    const bool AllBelowArrived=Falling.IsEmpty()&&!InFlightAtDisc&&BodyCount==B.WeighingCount&&
        (Holding||B.ConnectorCount==0);
    const bool Isolated=Supply.closed()&&!Supply.tripped&&(B.SupplyClosedRevision>0||Scope.ResumeIsolated);
    const double Angle=FMath::RadiansToDegrees(double(Inlet.angle_rad));
    auto StopFlow=[&](bool FullSeat,double RunOnKg=0.){
        if(Closing||(!FullSeat&&Holding))return;
        Holding=!FullSeat;Closing=FullSeat;
        OpeningDegrees=FullSeat?0.:FMath::Clamp(Angle,0.,Aperture.HoldDegrees);
        if(Holding)HoldStartKg=Load.kg;
        SeatStableSince=-1;PreviousMean=-1;LoadReady=false;
        if(FullSeat){
            AtRequest=Passed;LoggedSeat=false;
            Report.Inlet.Requested(Now,Angle,FMath::CeilToInt(RunOnKg/GrainKg),RunOnKg);
        }
        UE_LOG(LogTemp,Display,TEXT("V102_METER_%s capture=%lld source=%d sim=%.4f angle=%.2f command=%.2f load_g=%.6f peak_g_s=%.6f target_g=%.6f trim=%d"),
            FullSeat?TEXT("CLOSE"):TEXT("HOLD"),Scope.Capture,I,Now,Angle,OpeningDegrees,1000*Load.kg,1000*PeakRate,1000*Goal,HasTrim);
    };
    if(!Paired){
        // Between valid 50 ms integrations keep the previous command. A stale scale must fail closed.
        // Ownership can be temporarily unknown while the scale keeps sampling.
        // Date freshness from the sensor, even between two paired decisions.
        const bool HaveReading=Load.valid&&Load.window_seconds>0&&Load.sample_seconds<=Now;
        const double LastReading=HaveReading?Load.sample_seconds:(PairedTime>=0?PairedTime:ArmedSeconds);
        if(MayClose&&Now-LastReading>.25){
            StopFlow(true);LoadReady=false;Fault=true;Reason=TEXT("WH-101 로드셀 표본 만료 · 계량 중단");
        }
        return;
    }
    if(!B.DoseFinalized&&!Report.Rejected){Report.LoadSeconds=Now;Report.LoadKg=Load.kg;}
    const bool Continuous=PairedTime>=0&&FMath::Abs((Now-Load.window_seconds)-PairedTime)<=double(C.dt)*.5;
    const double Rate=Continuous?FMath::Max(0.,(Load.kg-PreviousSensorKg)/Load.window_seconds):0.;
    // The raw derivative includes the impulse from grains landing on the scale.
    constexpr double FilterSeconds=.20;
    const double FilterGain=1.-std::exp(-Load.window_seconds/FilterSeconds);
    const double FilteredKg=Continuous?FilteredSensorKg+FilterGain*(Load.kg-FilteredSensorKg):Load.kg;
    const double FilteredRate=Continuous?FMath::Max(0.,(FilteredKg-FilteredSensorKg)/Load.window_seconds):0.;
    constexpr double BulkWindow=.40;
    const double BulkGain=1.-std::exp(-Load.window_seconds/BulkWindow);
    const double NextBulkMean=Continuous?BulkMeanKg+BulkGain*(FilteredKg-BulkMeanKg):FilteredKg;
    const double BulkRate=Continuous?FMath::Max(0.,(NextBulkMean-BulkMeanKg)/Load.window_seconds):0.;
    BulkMeanKg=NextBulkMean;
    PairedTime=Now;PreviousSensorKg=Load.kg;FilteredSensorKg=FilteredKg;
    if(Scope.ResumeIsolated&&Isolated&&AtTarget)StopFlow(true);
    if(!Closing&&!Holding&&MayClose){
        const double RemainingGrains=(Goal-Tolerance-PulseStartKg)/GrainKg;
        const bool LongTrim=HasTrim&&RemainingGrains>32.;
        const double Headroom=Goal-Tolerance-FMath::Max(Load.kg,FilteredKg);
        const bool EarlyBulk=!SmallDose&&!HasTrim&&Headroom>FMath::Max(96.*GrainKg,.30*Goal);
        const double ForecastRate=EarlyBulk?FilteredRate:LongTrim?FMath::Max(FilteredRate,.5*Rate):Rate;
        PeakRate=FMath::Max(ForecastRate,PeakRate*FMath::Exp(-Load.window_seconds));
        // The first cutoff uses only the WH reaction scale, its timestamps and shaft encoder.
        // For a large bulk dose, passage stops at the hold angle. Reserve that stroke,
        // the scale windows, flight time, and any larger run-on already measured for this batch.
        // For a short final pulse or small charge retain the full stroke and raw impact peak.
        const double StopAngle=RemainingGrains>32.?Aperture.HoldDegrees:0.;
        const double Stroke=FMath::Max(0.,Angle-StopAngle)/90.*C.wh_inlet_valve.travel_seconds;
        const double Transit=2*Load.window_seconds+.35;
        const double Lead=Stroke+Transit+(EarlyBulk||LongTrim?FilterSeconds:0.);
        const double Reserve=HasTrim?PeakRate*Lead:FMath::Max(PeakRate*Lead,1.25*LargestBulkRunOnKg);
        const double Base=PulseStartKg;
        const double Budget=FMath::Max(GrainKg*.5,(Goal-Tolerance-Base)*(SmallDose?.22:(HasTrim?.35:.82)));
        const double CutoffKg=Goal-Tolerance-Band;
        bool SensorCut=Load.kg>Base+Band&&(Load.kg+Reserve>=CutoffKg||Load.kg-Base>=Budget);
        if(EarlyBulk&&SensorCut&&Load.kg-Base<Budget){
            // Under steady inflow, the closing disc progressively restricts passage.
            // First reduce to a still-passable gap. Hold immediately if flight plus
            // half the stroke, or the measured run-on, can already consume the margin.
            const double ClosingReserve=FMath::Max(BulkRate*(Transit+.5*Stroke+FilterSeconds+BulkWindow),1.25*LargestBulkRunOnKg);
            if(Load.kg+ClosingReserve<CutoffKg){
                OpeningDegrees=FMath::Min(OpeningDegrees,.5*(Aperture.MinimumDegrees+BulkDegrees));
                SensorCut=false;
            }
        }
        // A lone grain can settle in the upstream bend at the normal metering aperture.
        // Only widen for a charge that cannot exceed the recipe even if all of it arrives.
        const bool WholeCharge=Scope.FullStock||(Scope.Count>0&&Scope.Count==B.TotalCount)||
            (Scope.Count==0&&B.TotalKg<=Goal+Tolerance);
        const bool DryBulk=!HasTrim&&Supply.open()&&Load.kg<Band&&
            FMath::Abs(FMath::RadiansToDegrees(Inlet.angle_rad)-OpeningDegrees)<.15;
        if(!DryBulk)DryBulkSince=-1;
        else if(DryBulkSince<0)DryBulkSince=Now;
        else if(Now-DryBulkSince>=6.){
            if(!WholeCharge)StopFlow(false);
            else{
                const double DryLimit=FMath::Min(FPlantInletAperture::MaxDegrees,FMath::Max(74.,Aperture.BulkDegrees+12.));
                BulkDegrees=OpeningDegrees=FMath::Min(DryLimit,OpeningDegrees+8.);
            }
            DryBulkSince=-1;
        }
        if(HasTrim&&PulseOpened<0&&FMath::RadiansToDegrees(Inlet.angle_rad)>=TrimDegrees-.15)PulseOpened=Now;
        const double Hold=SmallDose?.18:RemainingGrains>96.?1.5:RemainingGrains>32.?.75:.12;
        const bool ReachedReversal=HasTrim&&TrimReversalDegrees>0.&&Angle>=TrimReversalDegrees;
        // On a dry, long supply line the metering disc also throttles the carrier.
        // Keep the same bounded aperture until the scale sees the first arrival
        // or all eligible upstream grains have arrived or become stranded.
        const bool Carrying=CarrierStroke&&Sent.Num()>Passed.Num();
        if(SensorCut||(CarrierStroke&&Load.kg>PulseStartKg+Band)||ReachedReversal||
           (HasTrim&&!Carrying&&PulseOpened>=0&&Now-PulseOpened>=Hold))StopFlow(false,Reserve);
    }
    // With V101 isolated and every admitted grain already in WH, further V102 pulses cannot change the dose.
    const bool IsolatedMiss=Isolated&&BodyCount==Sent.Num()&&B.ConnectorCount==0&&!AtTarget;
    if((Holding&&TooMuch)||IsolatedMiss){
        StopFlow(true);
        if(IsolatedMiss&&(Scope.FullStock||BodyCount==0)){
            Fault=true;LoadReady=false;Reason=TEXT("공급 차단 후 이송할 계량분 또는 전량 도착 미확인");return;
        }
    }
    const bool HoldReached=Holding&&FMath::Abs(Angle-OpeningDegrees)<.15&&
        FMath::Abs(FMath::RadiansToDegrees(double(Inlet.target_rad))-OpeningDegrees)<.01;
    if(!HoldReached&&!(Closing&&Inlet.closed())){
        SeatStableSince=-1;PreviousMean=-1;LoadReady=false;
        if(Holding)Reason=TEXT("V102 계량 대기 각도로 이동 중");
        else if(Closing)Reason=TEXT("V102 최종 닫힘 · 실제 착좌 대기");
        else if(HasTrim)Reason=TEXT("V102 미세 투입 중");
        else Reason=PulseStartKg>0.?TEXT("V102 대량 보충 · 로드셀 증가율 관찰 중"):TEXT("V102 부분 개방 · 로드셀 증가율 관찰 중");
        return;
    }
    Reason=Holding?TEXT("V102 부분 닫힘 유지 · 잔여 낙하 및 로드셀 안정 대기"):TEXT("V102 착좌 · 로드셀 안정 대기");
    // Weigh at a stationary hold angle. The final proof still requires a seated V102 and
    // complete connector inventory. Any grains falling during that last stroke are rechecked.
    if(!Continuous||!AllBelowArrived||SeatSet!=B.WeighingSetRevision){
        SeatStableSince=-1;PreviousMean=-1;LoadReady=false;
    }
    SeatSet=B.WeighingSetRevision;
    if(!AllBelowArrived)return;
    if(SeatStableSince<0){SeatStableSince=Now;SeatWindow=0;SeatIntegral=0;}
    SeatIntegral+=Load.kg*Load.window_seconds;SeatWindow+=Load.window_seconds;
    if(SeatWindow<Criteria.StableSimulationSeconds)return;
    const double Mean=SeatIntegral/SeatWindow;
    // Once seated, a small fixed scale bias from material supported at a port
    // must not hold a verified downstream cohort forever. Keep the load-cell
    // agreement requirement for every refill decision while V102 can still dose.
    const bool Stable=PreviousMean>=0&&FMath::Abs(Mean-PreviousMean)<=Band&&
        (FMath::Abs(Mean-BodyKg)<=Band||(Closing&&Inlet.closed()&&BodyCount>0));
    PreviousMean=Mean;SeatIntegral=0;SeatWindow=0;
    if(!Stable){LoadReady=false;return;}
    // A closed metering valve can no longer correct this dose. Commit the actual
    // settled material after both end switches and load-cell agreement are proven.
    if(AtTarget||(Closing&&!Scope.FullStock&&BodyCount>0)){
        if(Holding){StopFlow(true);Reason=TEXT("계량 목표 도달 · V102 최종 닫힘");return;}
        Delivered=true;LoadReady=Isolated;
        Report.AwaitingStability=!LoadReady;
        Reason=LoadReady?TEXT("칭량 완료 · V101/V102 착좌 확인"):TEXT("칭량 완료 · V101 닫힘 대기");
    }else if(Holding&&MayClose&&Mean+Band<Goal-Tolerance){
        // Restart the flow forecast at the verified stationary load. A previous stroke's
        // delayed impact must not be carried over as inflow in the newly opened stroke.
        BulkMeanKg=FilteredSensorKg=Mean;
        const double Headroom=Goal-Tolerance-Mean;
        if(!HasTrim||SmallDose)
            LargestBulkRunOnKg=FMath::Max(LargestBulkRunOnKg,Mean-HoldStartKg);
        if(!HasTrim){
            // A first conservative hold is a measurement, not a commitment to short trim pulses.
            // Allow another bulk stroke only with room for the observed run-on and a new dose.
            const double BulkMargin=FMath::Max3(64.*GrainKg,.16*Goal,1.25*LargestBulkRunOnKg+8.*GrainKg);
            if(!SmallDose&&Headroom>BulkMargin&&Mean-PulseStartKg>Band){
                Holding=false;OpeningDegrees=BulkDegrees;PulseStartKg=Mean;
                PeakRate=0;SeatStableSince=-1;
                Reason=TEXT("V102 대량 보충 · 로드셀 증가율 관찰 중");
                UE_LOG(LogTemp,Display,TEXT("V102_BULK_REFILL capture=%lld source=%d sim=%.4f stable_g=%.6f goal_g=%.6f runon_g=%.6f angle=%.1f"),
                    Scope.Capture,I,Now,1000*Mean,1000*Goal,1000*LargestBulkRunOnKg,BulkDegrees);
                return;
            }
        }
        const double Remaining=(Goal-Mean)/GrainKg;
        // A dry pulse is evidence that the geometric minimum is not yet conveying this charge.
        // Keep the first stroke narrow and search for flow in small encoder increments.
        const double Limit=SmallDose?Aperture.BulkDegrees:
            (Remaining<=32.?FMath::Min(BulkDegrees,Aperture.TrimLimit(Remaining)):BulkDegrees);
        const double LastPulseGain=Mean-PulseStartKg;
        CarrierStroke=false;
        if(HasTrim){
            if(LastPulseGain<GrainKg*.5){
                const double Increment=FMath::Clamp((Goal-Mean)/GrainKg*.1,.25,3.);
                // Repeated empty pulses at the safe limit can precede a slug. Hold the seat
                // instead of opening wider with surplus stock and no upstream mass-flow sensor.
                const bool AtLimit=TrimDegrees>=Limit-.01&&(TrimReversalDegrees<=0.||TrimReversalDegrees>=Limit-.01);
                if(AtLimit&&++EmptyLimitPulses>=3&&SmallDose&&Sent.Num()>Passed.Num()&&Remaining>8.){
                    // Small strokes also throttle the carrier air. A long upstream tube
                    // can still contain the whole dose after three dry scale readings.
                    // Keep the carrier flowing at the same angle and reverse at
                    // the first measured gain. Repeat only while eligible stock remains.
                    CarrierStroke=true;
                }else if(AtLimit&&EmptyLimitPulses>=3){
                    StopFlow(true);
                    if(!Scope.FullStock&&BodyCount>0){Reason=TEXT("보충 유입 없음 · 현재 계량분 안정 확인 중");return;}
                    Fault=true;Reason=TEXT("V102 안전 개도에서 연속 3회 보충량 없음 · 이송할 계량분 또는 전량 도착 미확인");return;
                }
                TrimDegrees=FMath::Min(Limit,TrimDegrees+(SmallDose?1.5:Increment));
            }else{
                EmptyLimitPulses=0;
                if(LastPulseGain>(Goal-Mean)*.5)TrimDegrees=FMath::Max(Aperture.MinimumDegrees,TrimDegrees-3.);
                TrimDegrees=FMath::Min(TrimDegrees,Limit);
            }
        }else{
            TrimDegrees=Aperture.MinimumDegrees;
        }
        // At the final few grains the flight time can exceed an entire small stroke.
        // Reverse on encoder travel as well as load. Widen gradually only after a dry,
        // settled pulse; a multi-grain arrival shortens the following stroke.
        const bool LastFew=Headroom<=8.*GrainKg+Band;
        const bool GuardRunOn=SmallDose&&Headroom<=FMath::Max(32.*GrainKg,1.5*LargestBulkRunOnKg)+Band;
        if(LastFew||GuardRunOn){
            const double Span=Aperture.MinimumDegrees-Aperture.HoldDegrees;
            if(LastFew&&!FinalGrains)
                TrimReversalDegrees=Aperture.HoldDegrees+.20*FMath::Max(0.,Span);
            else if(TrimReversalDegrees<=0.)
                TrimReversalDegrees=Aperture.HoldDegrees+.65*(TrimDegrees-Aperture.HoldDegrees);
            else if(LastPulseGain<.5*GrainKg)
                TrimReversalDegrees+=LastFew?.35:.6;
            else if(LastPulseGain>1.5*GrainKg)
                TrimReversalDegrees-=.7;
            FinalGrains=LastFew;
            TrimReversalDegrees=FMath::Clamp(TrimReversalDegrees,FMath::Min(Aperture.HoldDegrees+.15,TrimDegrees),TrimDegrees);
        }
        HasTrim=true;Holding=false;OpeningDegrees=TrimDegrees;PulseStartKg=Mean;PulseOpened=-1;
        PeakRate=0;SeatStableSince=-1;LoggedSeat=false;
        UE_LOG(LogTemp,Display,TEXT("V102_TRIM capture=%lld source=%d sim=%.4f stable_g=%.6f goal_g=%.6f angle=%.1f reversal=%.2f"),
            Scope.Capture,I,Now,1000*Mean,1000*Goal,OpeningDegrees,TrimReversalDegrees);
    }
    if(Paired&&LoadReady&&LastReport<0){LastReport=Now;UE_LOG(LogTemp,Display,TEXT("V102_STABLE capture=%lld source=%d sim=%.9f load_kg=%.12g wh_ids=[%s] wh_kg=%.12g"),
        Scope.Capture,I,Now,Load.kg,*Ids(Body),BodyKg);}
}
