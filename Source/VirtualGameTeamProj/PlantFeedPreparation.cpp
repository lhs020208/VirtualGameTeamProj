#include "PlantFeedPreparation.h"
#include <limits>
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

FPlantFeedPreparation::FPlantFeedPreparation(const powder::GranularConfig& C,const std::vector<powder::PlantRoute>& Routes,
    const FPlantTransferTelemetry& Telemetry,double Required,bool Enabled)
    : Powered(C.plant_powered_valves), ParticleRadii(C.plant_particle_radii), Mass(Telemetry), Count(C.count), Radius(C.radius), RequiredStable(Required)
{
    TracePassage=FParse::Param(FCommandLine::Get(),TEXT("TraceSupplyPassage"));
    State.Enabled=Enabled;State.RequiredStableSeconds=Required;
    if(!Enabled)return;
    FPlantSimulationSnapshot Initial;Mass.Publish(Initial);
    if(!Initial.MassDiagnostic.IsEmpty()){GeometryError=Initial.MassDiagnostic;return;}
    const auto Gates=powder::plant_supplier_gates(C.plant_data);
    if(Gates.size()!=6||!FMath::IsFinite(Required)||Required<=0||Mass.ParticleMassKg<=0)
    {GeometryError=TEXT("공급 준비 구역 또는 안정 시간 설정을 확인할 수 없습니다.");return;}
    const auto Inlets=powder::plant_process_inlets(C.plant_data);
    int32 Index=0;
    for(const auto& Route:Routes)if(Route.phase==0)
    {
        if(Index>=int32(Gates.size())){GeometryError=TEXT("공급 밸브와 유로 수가 다릅니다.");break;}
        FSupply Supply;Supply.Gate=C.plant_data[Gates[Index++]];bool Downstream=false;
        for(int At:Route.cells)
        {
            if(At<16||size_t(At)+2>=C.plant_data.size()){GeometryError=TEXT("공급 유로 인덱스가 유효하지 않습니다.");break;}
            auto A=C.plant_data[At],B=C.plant_data[At+1],Meta=C.plant_data[At+2];
            if(!Downstream)
            {
                if(A.z>B.z&&A.z>=Supply.Gate.z&&Meta.z==0&&Meta.w==0){
                    // The phase-zero route describes the hopper barrel, cone and gate throat.
                    Supply.Upstream.Add({FVector3d(A.x,A.y,A.z),FVector3d(B.x,B.y,B.z),A.w,B.w,false});
                }
                if(!(A.z>=Supply.Gate.z&&B.z<Supply.Gate.z))continue;
                const double T=(A.z-Supply.Gate.z)/(A.z-B.z);
                A={float(A.x+(B.x-A.x)*T),float(A.y+(B.y-A.y)*T),Supply.Gate.z,float(A.w+(B.w-A.w)*T)};
                if(FMath::Abs(A.x-Supply.Gate.x)>1e-5||FMath::Abs(A.y-Supply.Gate.y)>1e-5)
                    GeometryError=TEXT("공급 유로가 실제 밸브 평면과 일치하지 않습니다.");
                Downstream=true;
            }
            const FVector3d V(A.x,A.y,A.z),W(B.x,B.y,B.z);
            if((W-V).SquaredLength()<1e-14||A.w<=0||B.w<=0||Meta.w!=0||(Meta.z!=0&&Meta.z!=1))
            {GeometryError=TEXT("공급 연결부 형상 형식을 확인할 수 없습니다.");break;}
            Supply.Cells.Add({V,W,A.w,B.w,Meta.z==1});
            // A/C inlet boxes use half-width A.w and half-height B.w, as plant_air does.
            // Particle-radius padding covers joints conservatively; it does not change any collision/flow field.
            const FVector3d Margin(FMath::Max(A.w,B.w)+Radius);
            Supply.Bounds+=V-Margin;Supply.Bounds+=V+Margin;Supply.Bounds+=W-Margin;Supply.Bounds+=W+Margin;
        }
        if(!Downstream||Supply.Cells.IsEmpty())GeometryError=TEXT("공급 밸브 아래 연결부를 찾을 수 없습니다.");
        if(size_t(Index)<=Inlets.size() && !Supply.Cells.IsEmpty()){
            const auto& G=C.plant_data[Inlets[Index-1]];
            Supply.InletStation=RouteStation(Supply,FVector3d(G.x,G.y,G.z));
            double At=0;
            for(const auto& Cell:Supply.Cells){
                At+=(Cell.B-Cell.A).Length();
                if(At+Radius<Supply.InletStation)continue;
                const FVector3d Margin(2*FMath::Max(Cell.RA,Cell.RB)+2*Radius);
                Supply.InletAndOutletBounds+=Cell.A-Margin;Supply.InletAndOutletBounds+=Cell.A+Margin;
                Supply.InletAndOutletBounds+=Cell.B-Margin;Supply.InletAndOutletBounds+=Cell.B+Margin;
            }
        }
        Supplies.Add(MoveTemp(Supply));
    }
    if(Index!=6)GeometryError=TEXT("LowPoly 공급 6개 연결부를 모두 확인해야 합니다.");
}

// Arc length along this branch distinguishes the two sides even on a U-shaped line.
double FPlantFeedPreparation::RouteStation(const FSupply& Supply,const FVector3d& P)
{
    double Distance=0,Best=TNumericLimits<double>::Max(),Station=0;
    for(const FCell& Cell:Supply.Cells){
        const FVector3d Axis=Cell.B-Cell.A;
        const double Length=Axis.Length();
        const double T=FMath::Clamp(FVector3d::DotProduct(P-Cell.A,Axis)/(Length*Length),0.,1.);
        const double D=(P-Cell.A-T*Axis).SquaredLength();
        if(D<Best){Best=D;Station=Distance+T*Length;}
        Distance+=Length;
    }
    return Station;
}

bool FPlantFeedPreparation::HeldBeforeInlet(int32 Path,const powder::Grain& P,int32 Id)const
{
    return Supplies.IsValidIndex(Path)&&Supplies[Path].InletClosed&&UpstreamOfInlet(Path,P,Id);
}

bool FPlantFeedPreparation::UpstreamOfInlet(int32 Path,const powder::Grain& P,int32 Id)const
{
    if(!Supplies.IsValidIndex(Path)||!Tracks.IsValidIndex(Id)||
       Tracks[Id].Source!=Path||!Tracks[Id].Passed)return false;
    const double R=ParticleRadii.empty()?Radius:ParticleRadii[Id];
    const FVector3d Position(P.x,P.y,P.z);
    const auto& S=Supplies[Path];
    return S.InletStation>=0&&(!S.InletAndOutletBounds.IsInsideOrOn(Position)||RouteStation(S,Position)+R<=S.InletStation);
}

bool FPlantFeedPreparation::InSupplier(int32 Supplier,const powder::Grain& P) const
{
    if(!Supplies.IsValidIndex(Supplier)||P.z<Supplies[Supplier].Gate.z)return false;
    for(const auto& Cell:Supplies[Supplier].Upstream){
        if(P.z>Cell.A.Z+Radius||P.z<Cell.B.Z-Radius)continue;
        const double T=FMath::Clamp((Cell.A.Z-P.z)/(Cell.A.Z-Cell.B.Z),0.,1.);
        const auto Centre=FMath::Lerp(Cell.A,Cell.B,T);
        if(FMath::Square(P.x-Centre.X)+FMath::Square(P.y-Centre.Y)<=FMath::Square(FMath::Lerp(Cell.RA,Cell.RB,T)+Radius))return true;
    }
    return false;
}

namespace
{
// A tilted cylindrical disc projects to an ellipse swept along Y by its half thickness.
// Measure the shortest clearance to that silhouette, including the neighbouring shaft sections.
double ProjectedDiscClearance(const FVector3d& Centre, double DiscRadius, double Half, double Angle)
{
    const double X=FMath::Abs(Centre.X);
    const double Y=FMath::Max(0.,FMath::Abs(Centre.Y)-Half*FMath::Sin(Angle));
    const double Minor=DiscRadius*FMath::Cos(Angle);
    if (Minor<=std::numeric_limits<double>::epsilon()*DiscRadius)
        return std::hypot(FMath::Max(0.,X-DiscRadius),Y);
    if (FMath::Square(X/DiscRadius)+FMath::Square(Y/Minor)<=1.) return 0.;
    // The closest point satisfies (x/a)^2+(y/b)^2=1 and its normal points to the grain.
    const double A2=DiscRadius*DiscRadius,B2=Minor*Minor;
    double Low=0,High=DiscRadius*std::hypot(X,Y);
    for (int Iteration=0;Iteration<32;++Iteration) {
        const double L=(Low+High)*.5;
        if (FMath::Square(DiscRadius*X/(L+A2))+FMath::Square(Minor*Y/(L+B2))>1.) Low=L;
        else High=L;
    }
    return std::hypot(X*Low/(Low+A2),Y*Low/(Low+B2));
}

// Intersect the downstream ray with the particle-expanded cylinder in disc coordinates.
// The square corner of the expansion is conservative at the rounded rim.
bool MayMeetDisc(const FVector3d& P,const FVector3d& D,double Radius,double Half)
{
    double Enter=0, Exit=std::numeric_limits<double>::max();
    if (FMath::Abs(D.Z)<1.e-12) {
        if (FMath::Abs(P.Z)>Half) return false;
    } else {
        const double A=(-Half-P.Z)/D.Z, B=(Half-P.Z)/D.Z;
        Enter=FMath::Max(Enter,FMath::Min(A,B));
        Exit=FMath::Min(Exit,FMath::Max(A,B));
    }
    const double A=D.X*D.X+D.Y*D.Y, B=P.X*D.X+P.Y*D.Y;
    const double C=P.X*P.X+P.Y*P.Y-Radius*Radius;
    if (A<1.e-24) return C<=0 && Enter<=Exit;
    const double Discriminant=B*B-A*C;
    if (Discriminant<0) return false;
    const double Root=FMath::Sqrt(Discriminant);
    return FMath::Max(Enter,(-B-Root)/A)<=FMath::Min(Exit,(-B+Root)/A);
}
}

FPlantFeedPreparation::FClosingForecast FPlantFeedPreparation::ForecastClosing(int32 Supplier,
    const std::vector<powder::Grain>& Velocities,const powder::PlantActuatorState& Valve,
    const powder::PlantActuatorSettings& Drive,double StepSeconds) const
{
    FClosingForecast Result;
    if (!Supplies.IsValidIndex(Supplier) || Velocities.size()!=Count || size_t(Tracks.Num())!=Count ||
        !FMath::IsFinite(Valve.angle_rad) || !FMath::IsFinite(Valve.omega_rad_s) ||
        !FMath::IsFinite(Valve.power_fraction) || !FMath::IsFinite(Drive.travel_seconds) ||
        Drive.travel_seconds<=0 || !(Drive.inertia_kg_m2>0) || !(Drive.torque_nm>0) ||
        !(StepSeconds>0) || Valve.tripped) return Result;
    Result.Valid=true;
    if (Valve.closed() || Valve.power_fraction<=0) return Result;
    const auto& Supply=Supplies[Supplier];
    const double Half=powder::plant_valve_disc_half_thickness_m;
    const double Speed=UE_DOUBLE_HALF_PI/Drive.travel_seconds;
    const double Accel=Drive.torque_nm*Valve.power_fraction/Drive.inertia_kg_m2;
    const double OpeningSpeed=FMath::Max(0.,double(Valve.omega_rad_s));
    // The next in-order control upload precedes the next integration step.
    const double ReverseSeconds=OpeningSpeed/Accel;
    const double Peak=FMath::Min(UE_DOUBLE_HALF_PI,Valve.angle_rad+OpeningSpeed*(StepSeconds+.5*ReverseSeconds));
    const FVector3d Centre(Supply.Gate.x,Supply.Gate.y,Supply.Gate.z);
    const FVector3d Down=(Supply.Cells[0].B-Supply.Cells[0].A).GetSafeNormal();
    for (int32 Id=0;Id<Tracks.Num();++Id) {
        if(Mass.Excluded(Id))continue;
        const auto& Track=Tracks[Id];
        if (Track.Source!=Supplier || !Track.InThroat || Track.Passed ||
            Track.State==EPassage::Unverified || Track.State==EPassage::Returned) continue;
        const auto& V=Velocities[Id];
        const FVector3d Velocity(V.x,V.y,V.z), Offset=Track.Previous-Centre;
        if (Velocity.ContainsNaN()) return FClosingForecast();
        const double DownSpeed=Velocity.Dot(Down);
        if (!(DownSpeed>0)) continue;
        const double R=ParticleRadii.empty()?Radius:ParticleRadii[Id];
        const double Bore=Supply.Cells[0].RA-R;
        const double X2=Offset.X*Offset.X;
        if (Bore<=0 || Bore*Bore<=X2 || Supply.Gate.w*Supply.Gate.w<=X2) continue;
        // Sections normal to the actual world-X shaft. The outer corner has
        // lateral projection chord*cos(theta)+half*sin(theta), before grain clearance.
        const double Chord=FMath::Sqrt(Supply.Gate.w*Supply.Gate.w-X2);
        const double Envelope=FMath::Sqrt(Chord*Chord+Half*Half);
        const double Wall=FMath::Sqrt(Bore*Bore-X2);
        const double Side=Offset.Y>=0?1.:-1.;
        auto Window=[&](double Lateral) {
            if (Lateral-R<Half) return -1.;
            const double Critical=FMath::Atan2(Half,Chord)+FMath::Acos(FMath::Clamp((Lateral-R)/Envelope,-1.,1.));
            const double Stroke=Peak-Critical;
            if (Stroke<0) return -1.;
            const double Ramp=Speed/Accel;
            const double Closing=Stroke<.5*Speed*Ramp?FMath::Sqrt(2.*Stroke/Accel):Stroke/Speed+.5*Ramp;
            return StepSeconds+ReverseSeconds+Closing;
        };
        const double BoreWindow=Window(Wall);
        if (BoreWindow<=0) continue;
        const double Outward=Side*Velocity.Y;
        const double Lateral=FMath::Clamp(Side*Offset.Y+Outward*BoreWindow,0.,Wall);
        const double PathWindow=Window(Lateral);
        if (PathWindow<=0) continue;
        const double EdgeY=Chord*FMath::Cos(Peak)+Half*FMath::Sin(Peak)+R;
        const double SideGap=EdgeY-Side*Offset.Y;
        if (SideGap>0 && Outward<=0) continue;
        const double SideTime=SideGap>0?SideGap/Outward:0.;
        const FVector3d Lip(Offset.X,Side*EdgeY,Side*(Chord*FMath::Sin(Peak)-Half*FMath::Cos(Peak)));
        const double DownTime=FMath::Max(0.,(Lip-Offset).Dot(Down)/DownSpeed);
        const double Arrival=FMath::Max(SideTime,DownTime);
        if (Arrival>PathWindow) continue;
        // Check the predicted grain and disc at the same instant. Motion along
        // the shaft can bring a wider chord into the path before the grain arrives.
        const double ReversingTime=FMath::Clamp(Arrival-StepSeconds,0.,ReverseSeconds);
        const double ClosingTime=FMath::Max(0.,Arrival-StepSeconds-ReverseSeconds);
        const double RampTime=FMath::Min(ClosingTime,Speed/Accel);
        const double ArrivalAngle=FMath::Clamp(Valve.angle_rad+
            OpeningSpeed*(FMath::Min(Arrival,StepSeconds)+ReversingTime)-.5*Accel*ReversingTime*ReversingTime-
            .5*Accel*RampTime*RampTime-Speed*(ClosingTime-RampTime),0.,UE_DOUBLE_HALF_PI);
        const FVector3d AtRim=Offset+Velocity*Arrival;
        const double Epsilon=2.*std::numeric_limits<float>::epsilon()*FMath::Max(1.,Centre.GetAbsMax());
        if (FMath::Square(AtRim.X)+FMath::Square(AtRim.Y)>FMath::Square(Bore+Epsilon)) continue;
        if (ProjectedDiscClearance(AtRim,Supply.Gate.w,Half,ArrivalAngle)+Epsilon<R) continue;
        if (Result.Count==0) {
            Result.FirstId=Id;Result.WindowSeconds=PathWindow;Result.ArrivalSeconds=Arrival;
        }
        Result.Ids.Add(Id);++Result.Count;Result.Kg+=Mass.ForId(Id);
    }
    return Result;
}

void FPlantFeedPreparation::TrackPoweredGates(const std::vector<powder::Grain>& Positions,
    const TArray<int32>& Sources, const std::vector<powder::PlantActuatorState>& Valves, double Time)
{
    if (!Powered || !State.Enabled || Supplies.Num()!=6 || !GeometryError.IsEmpty() || Time<=TrackTime) return;
    if (Positions.size()!=Count || Sources.Num()!=int32(Count) || Valves.size()<6 ||
        (!ParticleRadii.empty() && ParticleRadii.size()!=Count)) return;
    const bool First = TrackTime < 0;
    TrackTime = Time;
    for(int32 I=0;I<Supplies.Num();++I){
        const size_t Drive=Supplies.Num()+2+I;
        Supplies[I].InletClosed=Drive<Valves.size()&&Valves[Drive].closed()&&!Valves[Drive].tripped;
    }
    Tracks.SetNum(Sources.Num());
    for (int32 Id=0; Id<Sources.Num(); ++Id) {
        if(Mass.Excluded(Id))continue;
        FTrack& Track=Tracks[Id];
        Track.Source=Sources[Id];
        if (!Supplies.IsValidIndex(Track.Source)) continue;
        const auto& S=Supplies[Track.Source];
        const auto& P=Positions[Id];
        const FVector3d Position(P.x,P.y,P.z), Centre(S.Gate.x,S.Gate.y,S.Gate.z);
        const FVector3d Offset=Position-Centre, Previous=Track.Previous-Centre;
        Track.Previous=Position;
        const FVector3d Direction=(S.Cells[0].B-S.Cells[0].A).GetSafeNormal();
        const double Depth=Offset.Dot(Direction), Before=Previous.Dot(Direction);
        const double R=ParticleRadii.empty()?Radius:ParticleRadii[Id];
        const double Half=powder::plant_valve_disc_half_thickness_m;
        // Fixed downstream witness past every orientation of this finite disc. A rotating
        // plate alone cannot carry a stationary centre through this section of the bore.
        const double Witness=FMath::Sqrt(S.Gate.w*S.Gate.w+Half*Half)+R;
        const double Bore=FMath::Max(S.Cells[0].RA,S.Cells[0].RB)+R;
        Track.InThroat=FMath::Abs(Depth)<=Witness && (Offset-Depth*Direction).SquaredLength()<=Bore*Bore;
        if (First) {
            Track.State=InSupplier(Track.Source,P)?EPassage::Upstream:EPassage::Unverified;
            continue;
        }
        if (Track.State==EPassage::Unverified || Track.State==EPassage::Returned) continue;
        auto Confirm=[&]() {
            Track.Passed=true;
            Track.State=EPassage::Passed;
            if (TracePassage)
                UE_LOG(LogTemp,Display,TEXT("GATE_PASS supplier=%d id=%d sim_s=%.9f angle_deg=%.6f xyz=(%.9f,%.9f,%.9f) depth=%.9f"),
                    Track.Source,Id,Time,FMath::RadiansToDegrees(Valves[Track.Source].angle_rad),P.x,P.y,P.z,Depth);
        };
        if (Track.Passed) {
            // Above the entire sweep, or back on the upstream side of a seated plate.
            const bool Upstream=Depth < -Witness || (Valves[Track.Source].closed() && Offset.Z>=Half);
            if (Upstream && InSupplier(Track.Source,P)) Track.State=EPassage::Returned;
            continue;
        }
        if (Before<=Witness && Depth>Witness) {
            const FVector3d Crossing=Previous+(Offset-Previous)*((Witness-Before)/(Depth-Before));
            if ((Crossing-Witness*Direction).SquaredLength()<=Bore*Bore &&
                SupplyPath(P)==Track.Source) {
                Confirm();
            } else Track.State=EPassage::Unverified;
            continue;
        }
        if (!Track.InThroat) { Track.ClearDepth.Reset(); Track.State=EPassage::Upstream; continue; }
        // Same inverse world-X rotation and finite cylinder distance as valve_contacts.
        const double Angle=Valves[Track.Source].angle_rad;
        const double Sin=FMath::Sin(Angle), Cos=FMath::Cos(Angle);
        const double Y=Cos*Offset.Y+Sin*Offset.Z, Z=-Sin*Offset.Y+Cos*Offset.Z;
        const double Dr=FMath::Sqrt(Offset.X*Offset.X+Y*Y)-S.Gate.w;
        const double Dz=FMath::Abs(Z)-Half;
        const double Distance=FMath::Sqrt(FMath::Square(FMath::Max(0.,Dr))+FMath::Square(FMath::Max(0.,Dz)))
            +FMath::Min(0.,FMath::Max(Dr,Dz));
        // GPU coordinates are floats in metres. Keep a resting contact at float precision.
        const double Epsilon=2.*std::numeric_limits<float>::epsilon()*FMath::Max(1.,Centre.GetAbsMax());
        const FVector3d LocalDirection(Direction.X,Cos*Direction.Y+Sin*Direction.Z,-Sin*Direction.Y+Cos*Direction.Z);
        const bool Free=Depth>R && Distance>R+Epsilon &&
            !MayMeetDisc(FVector3d(Offset.X,Y,Z),LocalDirection,S.Gate.w+R+Epsilon,Half+R+Epsilon);
        if (Free) {
            // Even beside the rotating rim, require net downstream travel in clear bore.
            if (!Track.ClearDepth.IsSet()) Track.ClearDepth=Depth;
            if (Depth>Before && Depth-Track.ClearDepth.GetValue()>=R && SupplyPath(P)==Track.Source) {
                Confirm();
                continue;
            }
        } else Track.ClearDepth.Reset();
        Track.State=(Depth<0 || (Z>=0 && Distance<=R+Epsilon))?EPassage::Upstream:EPassage::Observing;
    }
}

int32 FPlantFeedPreparation::SupplyPath(const powder::Grain& P,int32 Id) const
{
    // The existing WH centre-of-particle boundary owns particles that have already entered the vessel.
    if(Mass.Classify(P)==EPlantMassRegion::Weighing)return INDEX_NONE;
    const FVector3d Point(P.x,P.y,P.z);
    for(int32 I=0;I<Supplies.Num();++I)
    {
        if (Tracks.IsValidIndex(Id) && Tracks[Id].Source==I && !Tracks[Id].Passed) continue;
        const auto& S=Supplies[I];if(!S.Bounds.IsInsideOrOn(Point))continue;
        if(P.z>=S.Gate.z&&FMath::Square(double(P.x)-S.Gate.x)+FMath::Square(double(P.y)-S.Gate.y)<=FMath::Square(S.Gate.w+Radius))continue;
        // Hydraulic centerlines and the collision mesh have different inner profiles.
        // Only a grain with a proven V101 crossing can use the narrow wall-contact
        // allowance inside its own tube. Keep valve ends and other routes exact.
        const bool Proven=Tracks.IsValidIndex(Id)&&Tracks[Id].Source==I&&Tracks[Id].Passed;
        const double GrainR=Proven&&!ParticleRadii.empty()?ParticleRadii[Id]:Radius;
        for(int32 K=0;K<S.Cells.Num();++K)
        {
            const auto& C=S.Cells[K];
            const auto Axis=C.B-C.A;const double Length=Axis.Length();
            const double Along=FVector3d::DotProduct(Point-C.A,Axis)/Length;
            if(Along < -Radius || Along > Length+Radius){
                // Continuous round elbows own the spherical cap between two
                // tangent cuts. Keep the flat limits on boxes and open ends.
                if(C.Rectangular||Along < -C.RA-Radius||Along > Length+C.RB+Radius)continue;
                if(Along<0&&(K==0||!S.Cells[K-1].B.Equals(C.A,1.e-5)))continue;
                if(Along>Length&&(K+1==S.Cells.Num()||!C.B.Equals(S.Cells[K+1].A,1.e-5)))continue;
            }
            const double T=FMath::Clamp(Along/Length,0.,1.);
            const auto Delta=Point-(C.A+T*Axis);
            if(C.Rectangular)
            {
                const FVector3d Side(-Axis.Y/Length,Axis.X/Length,0);
                if(FMath::Abs(FVector3d::DotProduct(Delta,Side))<=C.RA+Radius&&FMath::Abs(Delta.Z)<=C.RB+Radius)return I;
            }
            else{
                const bool Interior=Proven&&K>0&&K+1<S.Cells.Num();
                const double Margin=Interior?FMath::Max(Radius,FMath::Min(3.*GrainR,.15*FMath::Min(C.RA,C.RB))):Radius;
                if(Delta.SquaredLength()<=FMath::Square(FMath::Lerp(C.RA,C.RB,T)+Margin))return I;
            }
        }
    }
    return INDEX_NONE;
}

void FPlantFeedPreparation::ResetStability()
{
    StableSince=-1;StableIds.Empty();State.StableSeconds=0;State.SupplyConfirmedSimulationSeconds=-1;
}

bool FPlantFeedPreparation::Fail(const FString& Reason,EPlantFeedPreparationState Result)
{
    ResetStability();State.State=Result;State.Reason=Reason+TEXT(" · 출구 개방 취소 · 확인 후 새 요청으로 재시도하세요.");return false;
}

void FPlantFeedPreparation::SyncIntent(const FPlantControlTargets& C,double Time,double Now)
{
    if(!State.Enabled)return;
    if(State.Connection!=C.ObservationConnection)
    {State=FPlantFeedPreparationSnapshot();State.Enabled=true;State.Connection=C.ObservationConnection;State.RequiredStableSeconds=RequiredStable;ResetStability();LastTime=-1;}
    if(!C.WeighingOpen||!C.WeighingOpenRevision)
    {
        if(State.RequestRevision&&State.State!=EPlantFeedPreparationState::Opened&&State.State!=EPlantFeedPreparationState::Failed&&State.State!=EPlantFeedPreparationState::Empty)
            Fail(TEXT("닫기·전체 정지·연결 변경으로 준비 요청이 취소되었습니다."),EPlantFeedPreparationState::Cancelled);
        return;
    }
    if(State.RequestRevision!=C.WeighingOpenRevision)
    {
        State=FPlantFeedPreparationSnapshot();State.Enabled=true;State.Connection=C.ObservationConnection;
        State.RequiredStableSeconds=RequiredStable;State.RequestRevision=C.WeighingOpenRevision;State.RequestedSimulationSeconds=Time;
        State.State=EPlantFeedPreparationState::WaitingValves;State.Reason=TEXT("공급 밸브 닫힘 확인 중");ResetStability();LastTime=-1;
    }
    if(State.State==EPlantFeedPreparationState::Opened||State.State==EPlantFeedPreparationState::Failed||State.State==EPlantFeedPreparationState::Empty||State.State==EPlantFeedPreparationState::Cancelled)return;
    if(LastControlRevision!=C.Revision){ResetStability();LastControlRevision=C.Revision;}
    if(C.Suppliers||C.SupplyAPurgeEnabled||C.SupplyAPurgeGaugePa!=0)ResetStability();
    if(!C.Running)Fail(TEXT("계산 일시정지로 준비가 취소되었습니다."),EPlantFeedPreparationState::Cancelled);
    else if(!FMath::IsFinite(Now)||!FMath::IsFinite(C.WeighingOpenDeadline)||Now>=C.WeighingOpenDeadline)
        Fail(TEXT("공급 완료 확인 대기 시간이 초과되었습니다."));
    else if(!FMath::IsFinite(C.WeighingOpenLeaseUntil)||Now>C.WeighingOpenLeaseUntil)
        Fail(TEXT("제어 서비스의 최신 상태 확인이 끊겼습니다."));
}

bool FPlantFeedPreparation::Evaluate(const std::vector<powder::Grain>& P,double Time,double Now,const FPlantControlTargets& C,uint32 Applied,bool Continuing,bool PurgeApplied,double PurgeFlow,double PurgePressure,bool ResumingStroke)
{
    SyncIntent(C,Time,Now);
    if(!State.Enabled||!C.WeighingOpen||!C.WeighingOpenRevision||State.State==EPlantFeedPreparationState::Failed||State.State==EPlantFeedPreparationState::Empty||State.State==EPlantFeedPreparationState::Cancelled)return false;
    if(!GeometryError.IsEmpty())return Fail(GeometryError);
    if(P.size()!=Count||!FMath::IsFinite(Time)||Time<LastTime)return Fail(TEXT("입자 ID·좌표·해석 시간을 확인할 수 없습니다."));
    const bool NewTime=LastTime<0||Time>LastTime;LastTime=Time;State.ObservedSimulationSeconds=Time;
    State.WeighingKg=State.SupplyResidualKg=0;TArray<int32> Ids;State.SupplyResidualCount=0;State.SupplyResidualByPath.Init(0,6);
    for(int32 I=0;I<int32(P.size());++I)
    {
        if(Mass.Excluded(I))continue;
        const auto Region=Mass.Classify(P[I]);if(Region==EPlantMassRegion::Invalid)return Fail(TEXT("입자 좌표가 유효하지 않습니다."));
        if(Region==EPlantMassRegion::Weighing){Ids.Add(I);State.WeighingKg+=Mass.ForId(I);}
        else if(const int32 Path=SupplyPath(P[I],I);Path!=INDEX_NONE&&!HeldBeforeInlet(Path,P[I],I)){State.SupplyResidualKg+=Mass.ForId(I);++State.SupplyResidualCount;++State.SupplyResidualByPath[Path];}
    }
    for (int32 Id=0;Id<Tracks.Num();++Id) {
        if(Mass.Excluded(Id))continue;
        const auto& Track=Tracks[Id];
        if (Track.State==EPassage::Returned || Track.State==EPassage::Unverified)
            return Fail(TEXT("공급 밸브 통과 이력과 현재 위치 불일치"));
        if (Track.State==EPassage::Observing) {
            ResetStability();
            State.State=EPlantFeedPreparationState::WaitingSupplyResidual;
            State.Reason=TEXT("공급 밸브 하류 진입 관찰 중 · 칭량 출구 열림 대기");
            return false;
        }
    }
    State.WeighingCount=Ids.Num();
    if(C.Suppliers||Applied)
    {ResetStability();State.State=EPlantFeedPreparationState::WaitingValves;State.Reason=TEXT("공급 밸브 닫힘 확인 중 · 공급 A~F의 요청·실제 닫힘이 필요합니다.");return false;}
    if(State.SupplyResidualCount)
    {ResetStability();State.State=EPlantFeedPreparationState::WaitingSupplyResidual;State.Reason=FString::Printf(TEXT("공급 잔류 대기 · 연결부 %d개 (%.6f g)"),State.SupplyResidualCount,State.SupplyResidualKg*1000);return false;}
    if(C.SupplyAPurgeEnabled||C.SupplyAPurgeGaugePa!=0||PurgeApplied||PurgeFlow!=0||PurgePressure!=0)
    {ResetStability();State.State=EPlantFeedPreparationState::WaitingPurgeStop;State.Reason=TEXT("연결부 공기 정지 확인 중 · 공기 차단·압력 설정 0·유량 0 확인 후 칭량 안정을 시작합니다.");return false;}
    // A powered stroke already admitted for this transfer can reverse before the closed limit.
    // The inlet and purge interlocks above still apply while material continues to move.
    if(ResumingStroke)
    {
        State.State=EPlantFeedPreparationState::Ready;State.SupplyConfirmedSimulationSeconds=Time;
        return true;
    }
    if(Ids.IsEmpty()&&!Continuing)return Fail(TEXT("이송할 원료 없음"),EPlantFeedPreparationState::Empty);
    if(StableSince<0||StableIds!=Ids)
    {ResetStability();StableIds=MoveTemp(Ids);StableSince=Time;}
    if(NewTime)State.StableSeconds=FMath::Max(0.,Time-StableSince);
    if(State.StableSeconds<RequiredStable)
    {State.State=EPlantFeedPreparationState::WaitingWeighingStability;State.Reason=FString::Printf(TEXT("칭량 안정 확인 중 · 동일 입자 구성·질량 %.3f / %.3f초 (해석 시간)"),State.StableSeconds,RequiredStable);return false;}
    State.State=EPlantFeedPreparationState::Ready;State.Reason=TEXT("공급 완료 확인 · 동일 작업자 상태에서 기준량 확정·출구 개방 확인 중");
    if(State.SupplyConfirmedSimulationSeconds<0)State.SupplyConfirmedSimulationSeconds=Time;
    return true;
}

void FPlantFeedPreparation::Opened(double BaselineTime,double AppliedTime)
{
    State.BaselineCapturedSimulationSeconds=BaselineTime;State.OutletAppliedSimulationSeconds=AppliedTime;
    State.State=EPlantFeedPreparationState::Opened;
    State.Reason=BaselineTime<State.SupplyConfirmedSimulationSeconds?TEXT("공급 완료 확인 · 기존 이송 기준량 유지 후 출구 재개방 적용 확인"):TEXT("공급 완료·기준량 확보 후 출구 열림 적용 확인");
}

void FPlantFeedPreparation::CountSupplyConnectors(const std::vector<powder::Grain>& Positions,int32 (&Counts)[6],double* MassKg) const
{
    int32 CountsAtSource[6]{};double Weights[6]{};
    for(int32& N:Counts)N=-1;
    if(!State.Enabled||!GeometryError.IsEmpty()||Positions.size()!=Count)return;
    for(size_t Id=0;Id<Positions.size();++Id){
        if(Mass.Excluded(int32(Id)))continue;
        const auto& P=Positions[Id];
        if(Mass.Classify(P)==EPlantMassRegion::Invalid)return;
        const int32 Source=SupplyPath(P,int32(Id));
        if(Source>=0&&Source<6&&!HeldBeforeInlet(Source,P,int32(Id))){++CountsAtSource[Source];Weights[Source]+=Mass.ForId(Id);}
    }
    for(int I=0;I<6;++I){Counts[I]=CountsAtSource[I];if(MassKg)MassKg[I]=Weights[I];}
}
int32 FPlantFeedPreparation::SupplyAInventory(const std::vector<powder::Grain>& Positions,int32 Supplier) const
{
    if(!State.Enabled||!GeometryError.IsEmpty()||Positions.size()!=Count)return -1;
    int32 N=0;
    for(int32 Id=0;Id<int32(Positions.size());++Id){if(Mass.Excluded(Id))continue;const auto& P=Positions[Id];if(Mass.Classify(P)==EPlantMassRegion::Invalid)return -1;if(SupplyPath(P,Id)==Supplier)++N;}
    return N;
}
