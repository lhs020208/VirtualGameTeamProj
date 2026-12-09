#include "PowderPlantTest.h"
#include "UObject/Package.h"
#include "powder/demo_plant.hpp"
#include "Engine/GameViewportClient.h"
#include <iomanip>
#include "powder/plant_pressure.hpp"
#include "PlantSupplyPressureTelemetry.h"
#include "powder/plant_feed_brake.hpp"
#include "ProcessPlantBinding.h"
#include "PlantVisibilityController.h"
#include "ProcessUIStateAdapter.h"
#include "ProcessControlService.h"
#include "PlantTransferTelemetry.h"
#include "PlantFeedPreparation.h"
#include "PlantSupplyABatch.h"
#include "PlantDoseValidation.h"
#include "PlantDoseTrace.h"
#include "PlantWorkerDose.h"
#include "PlantRecipeException.h"
#include "Misc/SecureHash.h"
#include <condition_variable>
#include "PlantInletDose.h"
#include "PlantTransferDiagnostics.h"
#include "PlantBendDiagnostics.h"
#include "PlantMixerObstacles.h"
#include "PlantForeignCharge.h"
#include "Camera/CameraActor.h"
#include "powder/plant.hpp"
#include "powder/plant_charge.hpp"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "InputCoreTypes.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformMisc.h"
#include "HAL/IConsoleManager.h"
#include "UnrealClient.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include <algorithm>
#include <atomic>
#include <thread>
#include <mutex>
#include <sstream>
#include <chrono>
namespace {
// Work/pause proportion of the particle worker. GPU scheduling remains with the OS.
TAutoConsoleVariable<float> SimplifiedDuty(TEXT("plant.SimplifiedDuty"),.65f,TEXT("Simplified solver work fraction (0.1 to 0.9)."));
TAutoConsoleVariable<int32> LocalStepLevel(TEXT("plant.LocalStepLevel"),2,TEXT("Simplified mode on reset: 0 uniform, 1 closed supplies, 2 all isolated contact islands."));
TAutoConsoleVariable<int32> SparseValveLoads(TEXT("plant.SparseValveLoads"),1,TEXT("Use contact-only valve reaction reduction on simplified mode reset."));
TAutoConsoleVariable<int32> PaceReference(TEXT("plant.PaceReference"),0,TEXT("Apply the same work/rest budget to formal mode for a shared-GPU comparison."));
void FillParticleTransforms(const std::vector<powder::Grain>& Points,const TArray<FVector>& Offsets,const FVector& Scale,TArray<TArray<FTransform>>& Transforms){
 for(auto& Group:Transforms)Group.Reset();
 for(const auto& A:Points){const FVector Center(A.x*100,-A.y*100,A.z*100);auto& Group=Transforms[int(A.w)];for(const FVector& Offset:Offsets)Group.Emplace(FQuat::Identity,Center+Offset,Scale);}
}


powder::PlantPressureTargets Reservoirs(const FVector& GaugePa,const TArray<double>& SupplierPa)
{
 powder::PlantPressureTargets P{GaugePa.X,GaugePa.Y,GaugePa.Z};
 P.individual=!SupplierPa.IsEmpty();
 if(P.individual){
  if(SupplierPa.Num()!=6)throw std::invalid_argument("six supplier pressure targets required");
  for(int I=0;I<6;++I)P.sources[I]=SupplierPa[I];
 }
 return P;
}
std::vector<powder::Grain> ReadCharge(const FString& Path,float& Radius,TArray<int32>& InitialCounts,int32 SupplierCount,TArray<int32>& SupplierById,const TArray<double>& OverrideMm,TArray<float>& Radii,std::array<float,6>& SupplierRadii){
 InitialCounts.Init(0,SupplierCount);SupplierById.Empty();Radii.Reset();Radius=0;
 FString Text;if(!FFileHelper::LoadFileToString(Text,*Path))throw std::runtime_error("particle charge file missing");
 std::istringstream File(TCHAR_TO_UTF8(*Text));std::string Line;std::getline(File,Line);std::vector<powder::Grain> P;
 while(std::getline(File,Line)){std::replace(Line.begin(),Line.end(),',',' ');std::istringstream Row(Line);unsigned Id,Type;std::string Supplier;float X,Y,Z,R,D;
  if(!(Row>>Id>>Type>>Supplier>>X>>Y>>Z>>R>>D)||Id!=P.size()||!std::isfinite(R)||R<.001f||R>=.01f||D!=1200||Type>=32)
   throw std::runtime_error("invalid charge: expected radius [1,10) mm and density 1200 kg/m3");
  int32 Source=INDEX_NONE;
  if(Supplier.size()==6&&Supplier.substr(0,5)=="H-101"&&Supplier[5]>='A'&&Supplier[5]<'A'+SupplierCount){
   Source=Supplier[5]-'A';++InitialCounts[Source];
   if(OverrideMm.IsValidIndex(Source))R=float(OverrideMm[Source]*.0005);
   if(Source<6){
    if(SupplierRadii[Source]!=0&&SupplierRadii[Source]!=R)throw std::runtime_error("multiple radii in a single supply hopper");
    SupplierRadii[Source]=R;
   }
  }
  if(!std::isfinite(R)||R<.001f||R>=.01f)throw std::runtime_error("invalid configured hopper diameter");
  Radius=FMath::Max(Radius,R);Radii.Add(R);SupplierById.Add(Source);P.push_back({X,Y,Z,float(Type)});
 }if(P.empty())throw std::runtime_error("empty particle charge");return P;
}
std::vector<powder::Grain> PrepareCharge(const FString& Root,int32 SupplierCount,const TArray<double>& Diameters,
 const TArray<int32>* RequestedCounts,float& Radius,TArray<int32>& Counts,TArray<int32>& Ids,
 TArray<float>& Radii,std::array<float,6>& SupplierRadii){
 auto P=ReadCharge(Root/TEXT("test_charge.csv"),Radius,Counts,SupplierCount,Ids,Diameters,Radii,SupplierRadii);
 if(!RequestedCounts)return P;
 const float DefaultRadius=Radius;
 for(int I=0;I<SupplierCount&&I<6;++I){
  if(SupplierRadii[I]<=0)SupplierRadii[I]=Diameters.IsValidIndex(I)?float(Diameters[I]*.0005):DefaultRadius;
  if(!std::isfinite(SupplierRadii[I])||SupplierRadii[I]<.001f||SupplierRadii[I]>=.01f)throw std::runtime_error("invalid hopper diameter");
  if(RequestedCounts->IsValidIndex(I)&&(*RequestedCounts)[I]>0)Radius=FMath::Max(Radius,SupplierRadii[I]);
 }
 auto Data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
 auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));
 std::vector<int> BySource(Ids.begin(),Ids.end()),Desired(RequestedCounts->begin(),RequestedCounts->end());
 auto Charge=powder::resize_plant_charge(Data,Routes,P,BySource,Desired,Radius,&SupplierRadii);
 Ids.Reset();Radii.Reset();
 for(int Source:Charge.suppliers){Ids.Add(Source);Radii.Add(SupplierRadii.at(Source));}
 if(!Radii.IsEmpty())Radius=*std::max_element(Radii.GetData(),Radii.GetData()+Radii.Num());
 Counts=*RequestedCounts;
 return std::move(Charge.particles);
}
std::vector<powder::Grain> ReadDemoCharge(const FString& Path,float& Radius){
 TArray<int32> Counts,Ids;TArray<float> Radii;std::array<float,6> SupplierRadii{};
 return ReadCharge(Path,Radius,Counts,6,Ids,{},Radii,SupplierRadii);
}
void Count(const std::vector<powder::Grain>& P,int& WH,int& RH,int& MX,const FVector& Min,const FVector& Max,
           const FPlantTransferTelemetry* Telemetry=nullptr)
{
    WH=RH=MX=0;
    for(size_t Id=0;Id<P.size();++Id){
        if(Telemetry&&Telemetry->Quarantined(int32(Id)))continue;
        const auto& A=P[Id];
        if(std::hypot(A.x,A.y)<.355&&A.z>.603&&A.z<1.78)++WH;
        if(std::hypot(A.x-3,A.y)<.255&&A.z>2.163&&A.z<3.7)++RH;
        if(A.x>Min.X&&A.x<Max.X&&A.y>Min.Y&&A.y<Max.Y&&A.z>Min.Z&&A.z<Max.Z)++MX;
    }
}
}
#include "PowderPlantLegacyDemoRuntime.inl"
#include "PowderPlantDemo.inl"
struct FPlantRuntime {
 TArray<FVector> ForeignCentres;
 FPlantSimulationSnapshot Published;
 std::thread Thread;std::mutex Mutex;std::atomic<bool> Quit{false};
 FPlantControlTargets Mailbox;
 FPlantExceptionSnapshot ExceptionOffer;
 FGuid ReviewedOffer,LastCommittedOffer;
 int64 CommittedRevision=0;
 bool OfferAccepted=false,ClearPreviousException=false;
 int64 OfferConnection=0;
 std::condition_variable OfferReply;
 int64 ScopedPressureUploadedRevision=0;double ScopedPressureUploadedPa=0;
 TArray<double> PublishedNominalSources;double PublishedNominalCommon=0;
 // Reused on the game thread after copying a published generation under Mutex.
 std::vector<powder::Grain> DisplayPoints;
 TArray<TArray<FTransform>> DisplayTransforms;
 std::vector<powder::Grain> Points;std::string Error;double Time=0,Wall=0,Angle=0;
 int Phase=0,WH=0,RH=0,MX=0;bool HopperOpen=false,ReceiverOpen=false;uint32 OpenSuppliers=0;uint64 Generation=1;
 FPlantRuntime(powder::GranularConfig C,std::vector<powder::Grain> P,std::vector<powder::PlantRoute> Routes,double Timeout,double Fraction,double TransferWait,bool Start,double Pressure,double Speed,FPlantTransferSettings TransferSettings,FVector CountMin,FVector CountMax,bool Regulated,bool GuardOpening,TArray<int32> SupplierById,EPlantForeignCharge ForeignCharge):Points(P){
  Mailbox.Running=Start;Mailbox.Pressure=Pressure;Mailbox.RPM=15;
  Thread=std::thread([this,C=std::move(C),P=std::move(P),Routes=std::move(Routes),Timeout,Fraction,TransferWait,TransferSettings,CountMin,CountMax,Regulated,GuardOpening,ForeignCharge,SupplierById=MoveTemp(SupplierById)]()mutable{
   FPlantRecipeException Fault;double CompletedSeconds=0;
   try{
    FPlantControlTargets Control;{std::lock_guard<std::mutex>L(Mutex);Control=Mailbox;}
    // Fingerprint the actual solver inputs in permanent ID order. Initial velocities are zero.
    FSHA1 LayoutHash;
    auto Bytes=[&](const void* Data,uint32 Size){if(Size)LayoutHash.Update(static_cast<const uint8*>(Data),Size);};
    const bool ForeignPair=ForeignCharge!=EPlantForeignCharge::None;
    if(ForeignPair){constexpr char Layout[]="spheres-40mm-ab-v1";Bytes(Layout,sizeof(Layout)-1);}
    Bytes(&C.count,sizeof(C.count));Bytes(P.data(),uint32(P.size()*sizeof(powder::Grain)));
    Bytes(SupplierById.GetData(),SupplierById.Num()*sizeof(int32));
    Bytes(C.plant_particle_radii.data(),uint32(C.plant_particle_radii.size()*sizeof(float)));
    Bytes(C.plant_supplier_radii.data(),6*sizeof(float));Bytes(&C.radius,sizeof(C.radius));Bytes(&C.dt,sizeof(C.dt));
    Bytes(&C.simplified_plant,sizeof(C.simplified_plant));Bytes(&C.backend,sizeof(C.backend));
    Bytes(C.plant_data.data(),uint32(C.plant_data.size()*sizeof(powder::Grain)));
    for(const auto& Route:Routes){const uint32 N=uint32(Route.cells.size());Bytes(&Route.phase,sizeof(Route.phase));Bytes(&N,sizeof(N));Bytes(Route.cells.data(),N*sizeof(int));}
    LayoutHash.Final();uint8 Digest[20];LayoutHash.GetHash(Digest);
    const FString InitialLayout=SupplierById.Num()==int32(P.size())?BytesToHex(Digest,20):FString();
    FPlantTransferTelemetry Telemetry(C,Routes,TransferSettings);
    FPlantFeedPreparation Preparation(C,Routes,Telemetry,TransferSettings.StableSimulationSeconds,GuardOpening&&C.count>0);
    FPlantSupplyABatch Batch(C,SupplierById,Telemetry,Preparation,Regulated&&GuardOpening);
    FPlantInletDose InletDose;
    FPlantWorkerDose DoseCutoff(Regulated&&GuardOpening);
    int64 LastBatchCaptureAttempt=0,AuthorizedMixerRevision=0,LastDoseAttempt=0,LastTransitionAttempt=0;
    int64 ObservationConnection=Control.ObservationConnection;Telemetry.ResetConnection(ObservationConnection);
    Telemetry.Observe(P,0,false,false);
    double AppliedPressure=Control.Pressure;auto Gates=powder::plant_supplier_gates(C.plant_data);
    int HopperGate=powder::plant_weighing_gate(C.plant_data),ReceiverGate=powder::plant_receiver_gate(C.plant_data);bool OpenHopper=false,PreviousHopper=false,OpenReceiver=false,PreviousReceiver=false;
    const auto Inlets=powder::plant_process_inlets(C.plant_data);
    const bool FixedReceiverInlet=Inlets.size()==7;
    if(FixedReceiverInlet)C.plant_data[Inlets.back()+1].y=1.f;
    if(!Inlets.empty()&&(!Regulated||!C.plant_powered_valves))throw std::invalid_argument("V102 requires regulated flow and powered valve feedback");
    FPlantInletAperture Apertures[6];
    for(int32 I=0;I<6&&size_t(I)<Inlets.size();++I)
     Apertures[I]=FPlantInletAperture::ForSupplier(C,I,Inlets[I]);
    uint32 AppliedInletTargets=0;
    uint32 ClosureGuardMask=0;
    uint32 Open=0,PreviousRequest=0,All=Gates.size()==32?~uint32(0):(uint32(1)<<Gates.size())-1;
    powder::PlantPressureState PressureState;
    powder::PlantReceiverAirSelector VacuumIsolation;
    TArray<double> AppliedSources=Control.SupplierPa;FVector AppliedTargets=Control.GaugePressurePa;int64 PressureRevision=Control.Revision;
    auto SuppliesAtAtmosphere=[&](){
     for(double Pa:AppliedSources)if(Pa!=0)return false;
     for(double Pa:Control.SupplierPa)if(Pa!=0)return false;
     return true;
    };
    double PressureAppliedTime=0;int64 RejectedTransferPressure=0;
    const bool PurgeSupported=Regulated&&GuardOpening;
    powder::PlantSupplyAPurgePath PurgePaths[6];
    if(PurgeSupported)for(int I=0;I<6;++I)PurgePaths[I]=powder::plant_supply_purge_path(C.plant_data,Routes,I);
    int64 PurgeAppliedRevision=0,CancelledPurgeRevision=0;
    double SupplyResidualKg[6]{};int32 SupplyResidual[6]={-1,-1,-1,-1,-1,-1};
    auto ObserveResidual=[&](const std::vector<powder::Grain>& Current){if(C.count==0){for(int32& N:SupplyResidual)N=0;}else if(PurgeSupported)Preparation.CountSupplyConnectors(Current,SupplyResidual,SupplyResidualKg);};
    if(Regulated)PressureState=powder::plant_set_regulated_pressures(C.plant_data,Routes,
        Reservoirs(AppliedTargets,AppliedSources),0,0,false,false,false,{},nullptr,{Control.Running,true,&VacuumIsolation});
    else {powder::plant_set_manual_valves(C.plant_data,Routes,AppliedPressure,0,0,false,false);powder::plant_set_receiver_valve(C.plant_data,false);}
    FPlantSupplyPressureTelemetry ValvePressure(C.plant_data,Routes);
    int64 ValvePressureRevision=-1;TArray<FPlantSupplyValvePressure> ValvePressureValues;
    TArray<FVector> LatestCentres;
    auto Solver=[&](){
     if(!ForeignPair)return std::make_unique<powder::GranularGPU>(C,P,std::vector<powder::Grain>(P.size()));
     auto FullConfig=C;auto FullPoints=P;
     PlantForeignCharge::Append(FullConfig,FullPoints,Routes,SupplierById);
     LatestCentres=PlantForeignCharge::Centres(FullPoints,P.size());
     {std::lock_guard<std::mutex> lock(Mutex);ForeignCentres=LatestCentres;++Generation;}
     return std::make_unique<powder::GranularGPU>(FullConfig,FullPoints,std::vector<powder::Grain>(FullPoints.size()));
    }();
    auto& GPU=*Solver;
    auto PowderPositions=[&](){
     auto positions=GPU.snapshot();
     if(ForeignPair){LatestCentres=PlantForeignCharge::Centres(positions,P.size());positions.resize(P.size());}
     return positions;
    };
    auto PowderVelocities=[&](){
     auto velocities=GPU.velocity_snapshot();velocities.resize(P.size());return velocities;
    };
    auto LoadCell=GPU.plant_weighing_load();
    FDateTime LoadSampleUtc=FDateTime::UtcNow();
    auto MixerState=GPU.plant_mixer_state();
    auto PhysicalAngle=[&](){return C.plant_powered_mixer?MixerState.angle_rad:double(GPU.angle());};
    auto MixerTargetReady=[&](double Target){return C.plant_powered_mixer?(!MixerState.tripped&&std::abs(MixerState.target_rad_s/0.10471975511965977-Target)<.001&&MixerState.rpm()>0):true;};
    auto ValveStates=GPU.plant_valve_states();std::vector<double> ValveApertures(ValveStates.size(),0),LastValveAngles(ValveStates.size(),0);
    const bool CanDropPressure=Regulated&&GuardOpening&&C.count>0&&Gates.size()==6&&Batch.Snapshot().Supported&&Batch.Snapshot().Error.IsEmpty();
    if(FixedReceiverInlet&&!ValveApertures.empty()){ValveApertures.back()=1;LastValveAngles.back()=ValveStates.back().angle_rad;}
    const bool CanDriveVT=CanDropPressure&&C.plant_powered_valves&&ValveStates.size()>Gates.size();
    // Only the actuator input and the selected reservoir are overridden. The mailbox remains the operator/controller intent.
    auto Boundary=[&](const FVector& Gauge,const TArray<double>& Sources){
     auto P=Reservoirs(Gauge,Sources);
     if(Fault.Active()&&Fault.Pressure()){
      if(!P.individual){P.sources.fill(P.supply);P.individual=true;}
      P.sources[Fault.Event.Supplier]=Fault.Event.PressurePa;
     }
     return P;
    };
    auto ApplyFaultProtection=[&](){
     if(!Fault.Pending()&&!Fault.Active())return;
     if(std::any_of(ValveStates.begin(),ValveStates.end(),[](const auto& V){return V.tripped;})){
      Fault.Finish(TEXT("cancelled"),TEXT("밸브 과부하 보호"),GPU.time());return;
     }
     if(Fault.Event.Capture>0&&((InletDose.Current(Fault.Event.Capture,Fault.Event.Supplier)&&InletDose.Fault)||
        (DoseCutoff.State.BatchRevision==Fault.Event.Capture&&DoseCutoff.State.Cancelled&&
         Control.DoseCutoffRevision>0&&Control.DoseCutoffRevision==DoseCutoff.State.ArmRevision)||
        !Batch.Recovery.ForeignIds.IsEmpty()))
      Fault.Finish(TEXT("cancelled"),TEXT("자동 계량 보호 또는 오원료 감지"),GPU.time());
    };
    auto ObserveFault=[&](){
     if(!Fault.Event.BatchId.IsValid())return;
     const int I=Fault.Event.Supplier;
     if(Fault.Pressure())Fault.Observe(GPU.time(),AppliedSources.IsValidIndex(I)?AppliedSources[I]:AppliedTargets.X,PressureState.applied.source(I));
     else Fault.Observe(GPU.time(),Control.WeighingOpen?90.:0.,FMath::RadiansToDegrees(ValveStates[Gates.size()].angle_rad));
    };
    auto DriveTarget=[&](){C.plant_data[HopperGate+1].y=(OpenHopper||(Fault.Active()&&!Fault.Pressure()&&!ValveStates[Gates.size()].tripped))?1.f:0.f;};
    bool LastReceiverAirRequested=false;
    auto ReceiverPermit=[&](){
     const bool Healthy=!C.plant_powered_valves||(!ValveStates[Gates.size()+1].tripped&&!ValveStates[Gates.size()].tripped);
     return powder::PlantReceiverAirPermit{Control.Running,Healthy,&VacuumIsolation,Control.ReceiverAirRequested};
    };
    Preparation.TrackPoweredGates(P,SupplierById,ValveStates,0);
    Batch.Observe(P,0);
    ObserveResidual(P);
    auto ReadParticles=[&](){
     auto Current=PowderPositions();
     for(unsigned Id:GPU.quarantined_particles())Telemetry.Quarantine(int32(Id));
     Preparation.TrackPoweredGates(Current,SupplierById,ValveStates,GPU.time());
     const bool ToReceiver=Control.Running&&OpenHopper&&PressureState.transfer_m3s>0&&
         (!C.plant_powered_valves||ValveStates[Gates.size()].open());
     const bool ToMixer=Control.Running&&OpenReceiver&&
         (!C.plant_powered_valves||ValveStates[Gates.size()+1].open())&&
         (!PressureState.discharge_air_fitted||PressureState.discharge_m3s>0||
          (!LastReceiverAirRequested&&PressureState.vacuum_isolated));
     const int32 I=Batch.ActiveSupplier();
     const bool Purging=Control.Running&&PressureState.purge.enabled&&int32(PressureState.purge.supplier)==I&&PressureState.purge_m3s>0;
     const bool Feeding=Control.Running&&I>=0&&I<6&&PressureState.supply_m3s[I]>0;
     if(!ToReceiver&&!ToMixer&&!Feeding&&!Purging){Telemetry.ResetMotion();return Current;}
     using ELeg=FPlantTransferTelemetry::ELeg;
     for(int32 Id=0;Id<int32(Current.size());++Id){
      ELeg Leg=ELeg::None;
      if(Batch.SelectedForTransfer(Id)||Telemetry.MovingToReceiver(Id)){
       if(ToMixer&&!Batch.InMixer(Current[Id]))Leg=ELeg::Mixer;
       else if(ToReceiver&&Telemetry.Classify(Current[Id])!=EPlantMassRegion::Receiver)Leg=ELeg::Receiver;
      }else if((Feeding||Purging)&&SupplierById[Id]==I&&Preparation.HasPassageHistory(Id)&&
               Inlets.size()>size_t(I)&&ValveStates.size()>Gates.size()+2+I){
       const int32 Path=Preparation.SupplyPath(Current[Id],Id);
       const bool Admitting=ValveStates[Gates.size()+2+I].angle_rad>=FMath::DegreesToRadians(Apertures[I].MinimumDegrees)-.003;
       // A throttled inlet deliberately holds upstream stock; downstream grains and
       // grains outside their known tube can still be stranded with carrier air on.
       if(Telemetry.Classify(Current[Id])==EPlantMassRegion::Outside&&
          (Path==INDEX_NONE||(Path==I&&(Admitting||!Preparation.UpstreamOfInlet(I,Current[Id],Id)))))Leg=ELeg::Supply;
      }
      Telemetry.TrackMotion(Id,Current[Id],GPU.time(),Leg);
     }
     return Current;
    };
    auto PhysicalSupplyMask=[&](){uint32 Mask=0;for(size_t I=0;I<Gates.size()&&I<ValveStates.size();++I)if(!ValveStates[I].closed())Mask|=1u<<I;return Mask;};
    auto ValvesClosed=[&](){
     auto End=ValveStates.end();
     if(FixedReceiverInlet&&C.plant_powered_valves){
      if(ValveStates.empty()||!ValveStates.back().open())return false;
      --End;
     }
     return std::all_of(ValveStates.begin(),End,[](const auto& V){return V.closed()&&!V.tripped;});
    };
    auto PhysicalHopperOpen=[&](){return C.plant_powered_valves?!ValveStates[Gates.size()].closed():OpenHopper;};
    auto PhysicalReceiverOpen=[&](){return C.plant_powered_valves?!ValveStates[Gates.size()+1].closed():(Control.ReceiverOpen||OpenReceiver);};
    FPlantFeedBrakeSnapshot Brakes[6];powder::PlantFeedBrake BrakeControls[6];int64 BrakePendingRevisions[6]{};
    for(int I=0;I<6;++I){auto& Brake=Brakes[I];auto& BrakeControl=BrakeControls[I];Brake.Supported=Regulated&&GuardOpening&&!C.plant_powered_valves;
     if(Brake.Supported){BrakeControl=powder::plant_feed_brake(C.plant_data,I,C.plant_supplier_radii[I]>0?C.plant_supplier_radii[I]:C.radius);Brake.LowerFaceMetres=BrakeControl.region.z;Brake.ResponseTimeSeconds=BrakeControl.response_time_s;}}
    auto ObserveBrake=[&](const std::vector<powder::Grain>& State,const std::vector<powder::Grain>& Velocity,double At,int32 Only=INDEX_NONE){
     for(int Supplier=0;Supplier<6;++Supplier){auto& Brake=Brakes[Supplier];const auto& BrakeControl=BrakeControls[Supplier];
      if(!Brake.Supported||(Only!=INDEX_NONE&&Only!=Supplier))continue;
      Brake.Valid=State.size()==Velocity.size()&&State.size()==size_t(SupplierById.Num());if(!Brake.Valid)continue;
      Brake.GateOccupancyCount=powder::plant_closure_occupancy(C.plant_data[Gates[Supplier]],State,C.radius);Brake.PredictedSpillCount=0;
      for(int32 I=0;I<SupplierById.Num();++I)if(SupplierById[I]==Supplier&&powder::plant_feed_brake_spill_candidate(State[I],Velocity[I],C.plant_data[Gates[Supplier]],BrakeControl))++Brake.PredictedSpillCount;
      Brake.PredictedSpillKg=Brake.PredictedSpillCount*Telemetry.ForSource(Supplier);Brake.ObservedSimulationSeconds=At;
     }
    };
    ObserveBrake(P,std::vector<powder::Grain>(P.size()),0);
    FPlantTransferDiagnostics Diagnostics(C);FPlantBendDiagnostics BendDiagnostics;
    if(C.count>0)Diagnostics.Capture("initial",GPU,P,Telemetry,C,Routes,Control,Open,OpenHopper,OpenReceiver,true);
    UE_LOG(LogTemp,Display,TEXT("Plant actual OpenCL device: %hs"),GPU.device().c_str());
    const auto WallMemory=GPU.plant_memory_bytes();UE_LOG(LogTemp,Display,TEXT("Plant collision mode=%u particles=%u plant_bytes=%llu acceleration_bytes=%llu cache_bytes=%llu"),C.plant_wall_mode,C.count,(unsigned long long)WallMemory[0],(unsigned long long)WallMemory[1],(unsigned long long)WallMemory[2]);
    int PhaseNow=0;double StageStart=0,Active=0;
    int64 LastPreparationRevision=-1;
    int64 SpeedRun=0,SpeedApplied=0,SpeedRejected=0;
    double SpeedRPM=0,SpeedTime=-1,SpeedAngle=0;
    auto UseConfirmedSpeed=[&](){
     if(Control.MixRun>0&&Control.MixRun==SpeedRun&&Control.MixerEnabled)Control.RPM=SpeedRPM;
    };
    double LastMotorCommandRPM=0;double LastRPMStartAngle=0;double LastAppliedRPM=C.plant_powered_mixer?MixerState.rpm():0;
    double LastRPMApplicationTime=C.plant_powered_mixer?GPU.time():-1;int64 LastRPMRevision=0;
    bool HasAppliedRPM=C.plant_powered_mixer,WasPaused=false;
    int TransferFlowCell=-1;for(const auto& Route:Routes)if(Route.phase==1&&!Route.cells.empty())TransferFlowCell=Route.cells.front()+2;
    // Telemetry only: called under Mutex, with results from a completed GPU batch.
    auto Publish=[&](EPlantExecutionState Execution){
     Published.InitialParticleLayout=InitialLayout;ObserveFault();Published.ExceptionTest=Fault.Event;Published.PressureExceptionSupported=CanDropPressure;Published.ValveExceptionSupported=CanDriveVT;
     PublishedNominalSources=AppliedSources;PublishedNominalCommon=AppliedTargets.X;
     Published.Validity=EPlantValueValidity::Valid;Published.Execution=Execution;
     Published.PhysicalSeconds=Time;Published.InWeighingHopper=WH;Published.InReceiver=RH;Published.InMixer=MX;
     Telemetry.Publish(Published);
     auto& Load=Published.WeighingLoadCell;
     Load.Validity=LoadCell.valid?EPlantValueValidity::Valid:LoadCell.supported?EPlantValueValidity::Initializing:EPlantValueValidity::Unsupported;
     Load.Kg=LoadCell.kg;Load.UpdatedUtc=LoadSampleUtc;
     if(Published.SupplierDiametersMm.IsEmpty()){
      for(float Radius:C.plant_supplier_radii){
       const float R=Radius>0?Radius:C.radius;
       const double Mm=double(R)*2000., Rounded=FMath::RoundToDouble(Mm*1.e6)/1.e6;
       Published.SupplierDiametersMm.Add(float(Rounded*.0005)==R?Rounded:Mm);
      }
     }
     const bool CurrentInlet=!Batch.Snapshot().DoseFinalized&&Mailbox.Running&&Mailbox.ObservationConnection==Control.ObservationConnection&&
         Mailbox.RecoveryRevision==Control.RecoveryRevision&&InletDose.Current(Mailbox.InletDose.Capture,Mailbox.InletDose.Supplier);
     Published.InletDoseCapture=CurrentInlet?Control.InletDose.Capture:0;
     Published.InletDoseSupplier=CurrentInlet?Control.InletDose.Supplier:INDEX_NONE;
     Published.InletCloseRequested=CurrentInlet&&(InletDose.Closing||InletDose.Fault);Published.InletLoadReady=CurrentInlet&&InletDose.LoadReady;
     Published.InletDoseFault=CurrentInlet&&InletDose.Fault;Published.InletDoseReason=CurrentInlet?InletDose.Reason:FString();
     Published.Recovery=Batch.Recovery;
     Published.MixerMassKg=0;
     for(const auto& M:Batch.Recovery.Materials)Published.MixerMassKg+=M.Mixer*Telemetry.ForSource(M.Supplier);
     Published.ModelParticleMassKg=Telemetry.ForSource(Batch.ActiveSupplier());Published.FeedPreparation=Preparation.Snapshot();Published.DoseCutoff=DoseCutoff.State;
     Batch.ObserveAdditiveReady(Time,ValvesClosed()&&Open==0&&!OpenHopper&&!OpenReceiver&&
       !Control.Suppliers&&!Control.WeighingOpen&&!Control.ReceiverOpen&&SuppliesAtAtmosphere()&&AppliedTargets==FVector::ZeroVector&&
       Control.GaugePressurePa==FVector::ZeroVector&&!PressureState.purge.enabled&&PressureState.purge.gauge_pa==0&&PressureState.purge_m3s==0&&
       !Control.SupplyAPurgeEnabled&&Control.SupplyAPurgeGaugePa==0);
     Published.SupplyABrake=Brakes[0];Published.SupplyBBrake=Brakes[1];Published.SupplyCBrake=Brakes[2];Published.SupplyDBrake=Brakes[3];Published.SupplyEBrake=Brakes[4];Published.SupplyFBrake=Brakes[5];Published.SequentialBatch=Batch.SequentialSnapshot();Published.SupplyABatch=Batch.Snapshot();Published.MixerFeed=Batch.MixerSnapshot();Published.InitialBatchMixerFeed=Batch.InitialMixerSnapshot();Published.GPUDevice=UTF8_TO_TCHAR(GPU.device().c_str());
     for(int I=0;I<6;++I){auto& Purge=PlantPurgeFor(Published,I);
     const bool Selected=PressureState.purge.supplier==unsigned(I);Purge.Supported=PurgeSupported;Purge.Valid=PurgeSupported&&SupplyResidual[I]>=0;
     Purge.AppliedEnabled=Selected&&PressureState.purge.enabled;Purge.AppliedGaugePa=Selected?PressureState.purge.gauge_pa:0;Purge.FlowM3s=Selected?PressureState.purge_m3s:0;
     Purge.AppliedRevision=PurgeAppliedRevision;Purge.CancelledRevision=CancelledPurgeRevision;
     Purge.Diagnostic=Control.SupplyAPurgeRevision>0&&Control.SupplyAPurgeRevision<=CancelledPurgeRevision?
        TEXT("연결부 공기 요청 취소 · 연결/갱신/계산 상태를 확인하고 새 요청으로 재시도하세요."):FString();
     Purge.ResidualCount=FMath::Max(0,SupplyResidual[I]);Purge.ResidualKg=Purge.Valid?SupplyResidualKg[I]:0;
     Purge.ObservedSimulationSeconds=Time;Purge.InletMetres=FVector(PurgePaths[I].inlet.x,PurgePaths[I].inlet.y,PurgePaths[I].inlet.z);
     }
     if(TransferFlowCell>=0&&size_t(TransferFlowCell)<C.plant_data.size()){
      Published.Transfer.CalculatedCarrierFlowM3s=C.plant_data[TransferFlowCell].x;
      Published.Transfer.CarrierFlowValid=FMath::IsFinite(Published.Transfer.CalculatedCarrierFlowM3s)&&(Regulated||Published.Transfer.CalculatedCarrierFlowM3s>=0);
     }
     Published.AppliedSupplierMask=int32(OpenSuppliers);Published.AppliedHopperOpen=HopperOpen;Published.AppliedReceiverOpen=ReceiverOpen;
     Published.InletCount=int32(Inlets.size())-int32(FixedReceiverInlet);Published.ReceiverInletFixedOpen=FixedReceiverInlet;
     Published.RequestedInlets=AppliedInletTargets;
     Published.ClosureGuardMask=ClosureGuardMask;
     Published.ValveActuators.Empty();
     for(const auto& V:ValveStates){FPlantValveActuatorSnapshot A;A.TargetAngleDegrees=FMath::RadiansToDegrees(V.target_rad);A.AngleDegrees=FMath::RadiansToDegrees(V.angle_rad);A.AngularSpeedDegrees=FMath::RadiansToDegrees(V.omega_rad_s);A.MotorTorqueNm=V.motor_nm;A.ContactTorqueNm=V.contact_nm;A.NormalLoadN=V.normal_n;A.ElectricalWatts=V.electrical_w;A.EnergyJoules=V.energy_j;A.Voltage=V.voltage;A.Closed=V.closed();A.Open=V.open();A.Tripped=V.tripped;Published.ValveActuators.Add(A);}
     if(FixedReceiverInlet&&!Published.ValveActuators.IsEmpty())Published.ValveActuators.Pop(); // Only commandable drives participate in stop acknowledgements.
     if(C.plant_powered_valves){Published.AppliedSupplierMask=0;for(size_t I=0;I<Gates.size();++I)if(!ValveStates[I].closed())Published.AppliedSupplierMask|=1<<I;Published.AppliedHopperOpen=!ValveStates[Gates.size()].closed();Published.AppliedReceiverOpen=!ValveStates[Gates.size()+1].closed();}

     Published.MixRun=Control.AutomaticMixClock&&Control.MixerEnabled?AuthorizedMixerRevision:0;
     Published.SpeedAppliedRevision=SpeedApplied;Published.SpeedRejectedRevision=SpeedRejected;
     Published.SpeedAppliedSeconds=SpeedTime;Published.SpeedStartAngleRadians=SpeedAngle;
     {auto& D=Published.MixerDrive;D.Supported=C.plant_powered_mixer;D.TargetRPM=MixerState.target_rad_s/0.10471975511965977;D.ActualRPM=MixerState.rpm();D.Tripped=MixerState.tripped;D.Stopped=MixerState.stopped();D.MotorTorqueNm=MixerState.motor_nm;D.ContactTorqueNm=MixerState.contact_nm;D.ElectricalWatts=MixerState.electrical_w;D.EnergyJoules=MixerState.energy_j;D.PowerFraction=MixerState.power_fraction;D.NormalLoadN=MixerState.normal_n;}
     Published.AppliedRPM=LastAppliedRPM;Published.AppliedRPMValid=HasAppliedRPM;
     Published.AppliedRPMRevision=LastRPMRevision;Published.AppliedRPMSimulationSeconds=LastRPMApplicationTime;
     Published.Transfer.CarrierRegulated=Regulated;
     Published.ReceiverAssistFitted=PressureState.discharge_air_fitted;
     Published.WorkerRequestedReceiverDischargeAir=LastReceiverAirRequested;
     Published.ReceiverDischargeFlowM3s=PressureState.discharge_m3s;
     Published.ReceiverVacuumActive=PressureState.vacuum_active;
     Published.ReceiverVacuumIsolated=PressureState.vacuum_isolated;
     Published.PressureControlEnabled=Regulated;Published.AppliedPressureValid=Regulated;
     Published.AppliedSupplierPa.SetNum(6);for(int I=0;I<6;++I)Published.AppliedSupplierPa[I]=PressureState.applied.source(I);
     Published.AppliedGaugePressurePa=FVector(PressureState.applied.supply,PressureState.applied.weighing,PressureState.applied.receiver);
     if(ValvePressureRevision!=Control.Revision){
      ValvePressureValues=ValvePressure.Observe(C.plant_data,Routes,Published.AppliedGaugePressurePa,C.plant_powered_valves?uint32(Published.AppliedSupplierMask):Open,C.plant_powered_valves?uint32(Published.AppliedSupplierMask):Control.Suppliers,Regulated,PressureState.purge.supplier,PressureState.purge.enabled,Published.AppliedSupplierPa,C.plant_powered_valves?&ValveApertures:nullptr);ValvePressureRevision=Control.Revision;
     }
     Published.SupplyValvePressures=ValvePressureValues;Published.MixerAngleRadians=Angle;Published.AppliedRPMStartAngleRadians=LastRPMStartAngle;
     Published.ScopedPressureAppliedRevision=ScopedPressureUploadedRevision;Published.PressureAppliedRevision=PressureRevision;Published.PressureAppliedSimulationSeconds=PressureAppliedTime;
     Published.TransferPressureRejectedRevision=RejectedTransferPressure;Published.WeighingRegulatorM3s=PressureState.weighing_regulator_m3s;
     Published.ProcessedControlRevision=Control.Revision;Published.WorkerTargetRPM=Control.RPM;Published.WorkerMixerEnabled=Control.MixerEnabled;
     Published.UpdatedUtc=FDateTime::UtcNow();Published.PublishedWallSeconds=FPlatformTime::Seconds();++Published.Sequence;
     if(Batch.ActiveSupplier()==1&&((Control.Suppliers&2)||(Open&2)))PlantDoseTrace::Snapshot(TEXT("worker_publish"),Published);
    };
    {std::lock_guard<std::mutex>L(Mutex);Count(Points,WH,RH,MX,CountMin,CountMax,&Telemetry);Publish(Control.Running?EPlantExecutionState::Running:EPlantExecutionState::Paused);}
    auto LastPublish=std::chrono::steady_clock::now(),LastControl=LastPublish;
    auto EmptyDeadline=LastPublish;
    int ForeignStepCount=1;
    while(!Quit){
     {
      std::lock_guard<std::mutex>L(Mutex);Control=Mailbox;
      if(ClearPreviousException&&!Fault.Pending()&&!Fault.Active()&&!Fault.RestorePending){
       Fault=FPlantRecipeException();ClearPreviousException=false;
      }
      if(ExceptionOffer.BatchId.IsValid()&&ReviewedOffer!=ExceptionOffer.BatchId){
       ReviewedOffer=ExceptionOffer.BatchId;
       OfferAccepted=OfferConnection==Control.ObservationConnection&&
        !Fault.Active()&&!Fault.Pending()&&!Fault.RestorePending&&!Quit&&ExceptionOffer.Supplier>=0&&ExceptionOffer.Supplier<6&&
        ExceptionOffer.Threshold>0&&FMath::IsFinite(ExceptionOffer.DurationSeconds)&&ExceptionOffer.DurationSeconds>0&&
        ((CanDriveVT&&ExceptionOffer.Kind==TEXT("vt_open")&&ExceptionOffer.Target==TEXT("VT"))||
         (CanDropPressure&&ExceptionOffer.Kind==TEXT("supply_pressure_drop")&&ExceptionOffer.Target==ProcessPlantBinding::SupplierId(ExceptionOffer.Supplier)&&
          FMath::IsFinite(ExceptionOffer.PressurePa)&&FMath::Abs(ExceptionOffer.PressurePa)<=1000));
       OfferReply.notify_all();
      }
      if(LastCommittedOffer.IsValid()&&LastCommittedOffer==ReviewedOffer&&Fault.Event.BatchId!=ReviewedOffer)
       Fault.Arm(ExceptionOffer,CommittedRevision);
      if(Fault.Event.BatchId.IsValid()&&(Control.ExceptionBatch!=Fault.Event.BatchId||Control.ObservationConnection!=OfferConnection)){
       if(Control.ExceptionBatchFinished)Fault.Finish(Fault.Pending()?TEXT("unreached"):TEXT("ended"),TEXT("배치 종료"),GPU.time());
       else Fault.Finish(TEXT("cancelled"),Control.ExceptionStoppedBatch==Fault.Event.BatchId?TEXT("전체 정지로 시험 취소"):
        Control.ObservationConnection!=OfferConnection?TEXT("제어 연결 종료로 시험 취소"):TEXT("배치 취소"),GPU.time());
      }
     }
     Fault.Scope(Batch,GPU.time());
     UseConfirmedSpeed();
     const auto& MeterTarget=Control.InletDose;
     const bool HasMeter=MeterTarget.Capture>0&&MeterTarget.Supplier>=0&&MeterTarget.Supplier<6;
     const double GrainKg=HasMeter?Telemetry.ForSource(MeterTarget.Supplier):0.;
     const double TargetGrains=MeterTarget.Count>0?MeterTarget.Count:GrainKg>0?MeterTarget.Kg/GrainKg:0.;
     InletDose.Sync(MeterTarget,Control.ObservationConnection,Control.RecoveryRevision,
         HasMeter?Apertures[MeterTarget.Supplier]:FPlantInletAperture{},TargetGrains,Batch.Snapshot().InitialCount);
     const auto EffectiveInlets=[&](const FPlantControlTargets& Targets){
      uint32 Bits=Targets.ProcessInletTargets;
      if(!Batch.Snapshot().DoseFinalized&&(InletDose.Closing||InletDose.Fault)&&InletDose.Current(Targets.InletDose.Capture,Targets.InletDose.Supplier))
       Bits&=~(1u<<Targets.InletDose.Supplier);
      return Bits;
     };
     const uint32 RequestedInlets=Control.ProcessInletTargets;
     Control.ProcessInletTargets=EffectiveInlets(Control);
     const auto InletFraction=[&](int32 I)->float{
      if(FixedReceiverInlet&&I==6)return 1.f;
      if(!(Control.ProcessInletTargets&(1u<<I)))return 0.f;
      return InletDose.Current(Control.InletDose.Capture,I)?float(InletDose.OpeningDegrees/90.):1.f;
     };
     bool InletStrokeChanged=false;
     for(size_t I=0;I<Inlets.size();++I)InletStrokeChanged|=C.plant_data[Inlets[I]+1].y!=InletFraction(int32(I));
     if(Control.RecoveryRevision==0)Batch.RecoveryRevoked();
     if(Control.RecoveryRevision>0&&Control.RecoveryRevision>FMath::Max(Batch.Recovery.AcceptedRevision,Batch.Recovery.RejectedRevision)){
      auto Current=ReadParticles();std::lock_guard<std::mutex>L(Mutex);
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.RecoveryRevision!=Control.RecoveryRevision||Mailbox.RecoveryRequestId!=Control.RecoveryRequestId||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
      const bool Safe=ValvesClosed()&&!Control.ProcessInletTargets&&!AppliedInletTargets&&!Control.Running&&Open==0&&!OpenHopper&&!OpenReceiver&&Control.Suppliers==0&&!Control.WeighingOpen&&!Control.ReceiverOpen&&
       !Control.MixerEnabled&&HasAppliedRPM&&LastAppliedRPM==0&&SuppliesAtAtmosphere()&&AppliedTargets==FVector::ZeroVector&&Control.GaugePressurePa==FVector::ZeroVector&&
       !PressureState.purge.enabled&&PressureState.purge.gauge_pa==0&&PressureState.purge_m3s==0&&!Control.SupplyAPurgeEnabled&&Control.SupplyAPurgeGaugePa==0&&FPlatformTime::Seconds()<=Control.RecoveryDeadline;
      if(Safe)Batch.AdmitRecovery(Current,GPU.time(),Control.RecoveryCapture,Control.RecoveryRevision,Control.RecoveryRequestId);
      else{Batch.Recovery.RejectedRevision=Control.RecoveryRevision;Batch.Recovery.Reason=TEXT("재개 작업자 검증: 전체 정지 미확인 또는 요청 만료");}
     }
     const int64 PreviousDoseArm=DoseCutoff.State.ArmRevision;
     DoseCutoff.Sync(Control,Batch.ActiveSupplier(),Batch.Snapshot().CaptureRevision,GPU.time(),FPlatformTime::Seconds(),Telemetry.ForSource(Batch.ActiveSupplier()),Batch.Snapshot().InitialKg);
     if(DoseCutoff.State.ArmRevision!=PreviousDoseArm)PlantDoseTrace::Write(TEXT("worker_arm_received"),DoseCutoff.State.Supplier,GPU.time(),Published.Sequence,
        Control.Revision,Batch.Snapshot().CaptureRevision,0,0,0,0,DoseCutoff.State.RequestId.ToString());
     Control.Suppliers=DoseCutoff.Requests(Control); // worker-owned close latch defeats repeated stale open mailbox copies
     const bool PurgeIntent=Control.SupplyAPurgeEnabled||Control.SupplyAPurgeGaugePa!=0;
     const bool PurgeLease=Control.SupplyAPurgeRevision>0&&Control.SupplyAPurgeRevision>CancelledPurgeRevision&&
         FMath::IsFinite(Control.SupplyAPurgeLeaseUntil)&&FPlatformTime::Seconds()<=Control.SupplyAPurgeLeaseUntil;
     if(PurgeIntent&&(!PurgeSupported||!Control.Running||!PurgeLease))
         CancelledPurgeRevision=FMath::Max(CancelledPurgeRevision,Control.SupplyAPurgeRevision);
     powder::PlantSupplyAPurge DesiredPurge;
     if(PurgeSupported&&Control.Running&&PurgeLease)DesiredPurge={Control.SupplyAPurgeEnabled,Control.SupplyAPurgeGaugePa,unsigned(Control.SupplyPurgeSupplier)};
     if(Control.BatchCaptureRevision>0&&Control.BatchCaptureRevision!=LastBatchCaptureAttempt){
      auto Current=ReadParticles();std::lock_guard<std::mutex>L(Mutex);
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.BatchCaptureRevision!=Control.BatchCaptureRevision||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
      LastBatchCaptureAttempt=Control.BatchCaptureRevision;
      if(Open==0&&!OpenHopper&&!OpenReceiver&&!Control.Suppliers&&!Control.WeighingOpen&&!Control.ReceiverOpen)
          Batch.Capture(Current,GPU.time(),Control.BatchCaptureRevision,Control.BatchSupplier);
     }
     if(Control.DoseFinalizeRevision>0&&Control.DoseFinalizeRevision!=LastDoseAttempt){
      auto Current=ReadParticles();std::lock_guard<std::mutex>L(Mutex);
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.DoseFinalizeRevision!=Control.DoseFinalizeRevision||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
      const int32 Supplier=Batch.ActiveSupplier();
      const bool Ready=ValvesClosed()&&Control.Running&&FPlatformTime::Seconds()<=Control.DoseDeadline&&Open==0&&!OpenHopper&&!OpenReceiver&&
          !Control.Suppliers&&!Control.WeighingOpen&&!Control.ReceiverOpen&&
          ((!Control.MixerEnabled&&LastAppliedRPM==0)||(Batch.AdditiveScheduled()&&Control.MixerEnabled&&(C.plant_powered_mixer?MixerTargetReady(Control.RPM):LastAppliedRPM==double(float(Control.RPM)))))&&
          !PressureState.purge.enabled&&PressureState.purge.gauge_pa==0&&PressureState.purge_m3s==0&&
          !Control.SupplyAPurgeEnabled&&Control.SupplyAPurgeGaugePa==0;
      ObserveResidual(Current);
      Batch.Observe(Current,GPU.time());
      const bool NeedInletProof=!Inlets.empty()&&C.plant_powered_valves;
      const bool InletVerified=!NeedInletProof||(InletDose.Current(Control.DoseCaptureRevision,Supplier)&&
          !((AppliedInletTargets|Mailbox.ProcessInletTargets)&(1u<<Supplier))&&
          InletDose.LoadReady&&InletDose.PairedTime==GPU.time()&&!InletDose.Fault);
      const bool Settling=Ready&&Batch.Snapshot().Valid&&!Batch.Snapshot().ForeignCount&&Batch.Recovery.ForeignIds.IsEmpty()&&
        SupplyResidual[Supplier]>=0&&
        (!InletVerified||SupplyResidual[Supplier]>0||Batch.Snapshot().WeighingStableSeconds<TransferSettings.StableSimulationSeconds);
      // Keep stepping while a late arrival settles. Stop/reset revokes the token in the mailbox.
      if(!Settling){
       LastDoseAttempt=Control.DoseFinalizeRevision;
       if(Ready&&InletVerified&&SupplyResidual[Supplier]==0)Batch.FinalizeDose(Current,GPU.time(),Control.DoseCaptureRevision,Control.DoseFinalizeRevision,Control.DoseTargetKg,Control.DoseToleranceKg,Control.DoseFullStock,NeedInletProof?Control.InletDose.Count:0);
       else Batch.RejectDose(Control.DoseFinalizeRevision,TEXT("최종 계량 취소/만료 또는 실제 공급·출구 닫힘/공기 차단 미확인"),GPU.time());
       const auto& Dose=Batch.Snapshot();
       PlantDoseTrace::Write(TEXT("dose_finalized"),Batch.ActiveSupplier(),GPU.time(),Published.Sequence,Control.Revision,Dose.CaptureRevision,Dose.DoseFinalKg,Brakes[Batch.ActiveSupplier()].PredictedSpillKg);
       UE_LOG(LogTemp,Display,TEXT("A_DOSE_FINAL supplier=%d capture=%lld revision=%lld time=%.9f target_kg=%.12g tolerance_kg=%.12g measured_kg=%.12g selected=%d source=%d accepted=%d reason=%s"),Supplier,Dose.CaptureRevision,LastDoseAttempt,GPU.time(),Control.DoseTargetKg,Control.DoseToleranceKg,Dose.DoseFinalKg,Dose.WeighingCount,Dose.InventorySourceCount,Dose.DoseFinalized,*Dose.DoseReason);
      }
     }
     if(Control.BatchTransitionRevision>0&&Control.BatchTransitionRevision!=LastTransitionAttempt){
      auto Current=ReadParticles();std::lock_guard<std::mutex>L(Mutex);
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.BatchTransitionRevision!=Control.BatchTransitionRevision||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
      LastTransitionAttempt=Control.BatchTransitionRevision;
      const bool Ready=ValvesClosed()&&Control.Running&&FPlatformTime::Seconds()<=Control.BatchTransitionDeadline&&Open==0&&!OpenHopper&&!OpenReceiver&&
       !Control.Suppliers&&!Control.WeighingOpen&&!Control.ReceiverOpen&&
       ((Control.BatchAdditive&&Control.AdditiveScheduled&&Control.AdditiveDelaySeconds>0)?
        (Control.MixerEnabled&&(C.plant_powered_mixer?MixerTargetReady(Control.RPM):LastAppliedRPM==double(float(Control.RPM)))&&LastAppliedRPM>0):(!Control.MixerEnabled&&LastAppliedRPM==0))&&
       SuppliesAtAtmosphere()&&AppliedTargets==FVector::ZeroVector&&Control.GaugePressurePa==FVector::ZeroVector&&
       !PressureState.purge.enabled&&PressureState.purge.gauge_pa==0&&PressureState.purge_m3s==0&&!Control.SupplyAPurgeEnabled&&Control.SupplyAPurgeGaugePa==0;
      if(Ready){const bool Accepted=Control.BatchAdditive?
       Batch.BeginAdditive(Current,GPU.time(),Control.BatchTransitionCapture,Control.BatchTransitionRevision,Control.AdditiveScheduled,Control.AdditiveDelaySeconds,Control.BatchSupplier):
       Batch.Transition(Current,GPU.time(),Control.BatchTransitionCapture,Control.BatchTransitionRevision,Control.BatchCombine,Control.BatchSupplier);
       // Retire only the completed A transfer at the atomic B admission. The retained A ID ledger remains authoritative.
       if(Accepted&&(Control.BatchAdditive||!Control.BatchCombine)){Telemetry.ResetConnection(ObservationConnection);Telemetry.Observe(Current,GPU.time(),false,false);}
      }
      else Batch.RejectTransition(Control.BatchTransitionRevision,TEXT("원료 전환 취소/만료 또는 밸브·압력·공기·RPM 정지 미확인"));
      UE_LOG(LogTemp,Display,TEXT("AB_TRANSITION revision=%lld time=%.9f combine=%d accepted=%d reason=%s"),Control.BatchTransitionRevision,GPU.time(),Control.BatchCombine,Batch.SequentialSnapshot().TransitionRevision==Control.BatchTransitionRevision,*Batch.SequentialSnapshot().Reason);
     }
     // A fresh open releases the feeder. Closing/whole-stop engages it and a pause
     // keeps it engaged; resuming alone can never release upstream material.
     for(int Supplier=0;Supplier<6;++Supplier){auto& Brake=Brakes[Supplier];auto& BrakeControl=BrakeControls[Supplier];auto& BrakePendingRevision=BrakePendingRevisions[Supplier];
      if(!Brake.Supported)continue;const uint32 Bit=1u<<Supplier;
      const bool Wanted=(Control.Suppliers&Bit)?false:((Open&Bit)||Brake.Required);
      if(Wanted!=BrakeControl.enabled){
       auto Current=ReadParticles(),Velocity=PowderVelocities();std::lock_guard<std::mutex>L(Mutex);
       if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
       ObserveBrake(Current,Velocity,GPU.time());BrakeControl.enabled=Wanted;Brake.Required=Wanted;
       BrakePendingRevision=Control.Revision;
       if(Wanted){
        if(Batch.ActiveSupplier()==Supplier)Batch.SupplyCloseRequested(Current,GPU.time(),Control.Revision);
        PlantDoseTrace::Write(TEXT("worker_close_received"),Supplier,GPU.time(),Published.Sequence,Control.Revision,Batch.Snapshot().CaptureRevision,Batch.Snapshot().CloseRequestedPassedKg,Brake.PredictedSpillKg);
        Brake.RequestRevision=Control.Revision;Brake.RequestSimulationSeconds=GPU.time();Brake.OccupancyAtRequest=Brake.GateOccupancyCount;
        Brake.GuardDeferrals=0;Brake.GateClearSimulationSeconds=Brake.GateClosedSimulationSeconds=-1;Brake.PredictedSpillAtRequestKg=Brake.PredictedSpillKg;
        UE_LOG(LogTemp,Display,TEXT("FEED_BRAKE_REQUEST supplier=%d revision=%lld time=%.9f occupancy=%d predicted_extra_kg=%.12g passed_kg=%.12g source=%d"),Supplier,Control.Revision,GPU.time(),Brake.OccupancyAtRequest,Brake.PredictedSpillKg,Batch.Snapshot().CloseRequestedPassedKg,Batch.Snapshot().InventorySourceCount);
       }
       GPU.set_plant_feed_brake(BrakeControl,Supplier);
      }
     }
     Preparation.SyncIntent(Control,GPU.time(),FPlatformTime::Seconds());
     if(!Control.Running&&Fault.RestorePending){
      const auto Base=Reservoirs(AppliedTargets,AppliedSources);
      PressureState=powder::plant_set_regulated_pressures(C.plant_data,Routes,Base,Open,PreviousRequest,OpenHopper,PreviousHopper,OpenReceiver,{},C.plant_powered_valves?&ValveApertures:nullptr,ReceiverPermit());
      if(C.plant_powered_valves)GPU.update_plant_controls(C.plant_data);else GPU.update_plant_field(C.plant_data);
      ValvePressureRevision=-1;
      ObserveFault();Fault.RestorePending=false;
     }
     // Even a paused worker removes a revoked gas boundary before acknowledging the pause.
     if(!Control.Running&&(PressureState.purge.enabled||PressureState.purge.gauge_pa!=0||PressureState.discharge_m3s>0||PressureState.vacuum_active)){
      auto Cleared=powder::plant_set_regulated_pressures(C.plant_data,Routes,
          Reservoirs(AppliedTargets,AppliedSources),Open,PreviousRequest,OpenHopper,PreviousHopper,OpenReceiver,{},C.plant_powered_valves?&ValveApertures:nullptr,ReceiverPermit());
      if(C.plant_powered_valves)GPU.update_plant_controls(C.plant_data);else GPU.update_plant_field(C.plant_data);PressureState=Cleared;ValvePressureRevision=-1;PurgeAppliedRevision=Control.Revision;
     }
     if(Control.ObservationConnection!=ObservationConnection){
      ObservationConnection=Control.ObservationConnection;Batch.InvalidateCapture();
      LastBatchCaptureAttempt=LastDoseAttempt=LastTransitionAttempt=0;AuthorizedMixerRevision=0;
      Telemetry.ResetConnection(ObservationConnection);
      auto Current=ReadParticles();
      Batch.Observe(Current,GPU.time());
      Telemetry.Observe(Current,GPU.time(),PhysicalHopperOpen(),PhysicalReceiverOpen());
     }
     if(PhysicalReceiverOpen())Telemetry.ReceiverDischarging();
     if(!Control.Running){
      auto Now=std::chrono::steady_clock::now();
      if(!WasPaused||std::chrono::duration<double>(Now-LastPublish).count()>.1){
       // Capture the final completed batch once on pause; heartbeats do not step the solver.
       if(!WasPaused){BendDiagnostics.Flush();auto Final=ReadParticles();Batch.Observe(Final,GPU.time());ObserveBrake(Final,PowderVelocities(),GPU.time());ObserveResidual(Final);Telemetry.Observe(Final,GPU.time(),PhysicalHopperOpen(),PhysicalReceiverOpen());if(C.count>0)Diagnostics.Capture("pause",GPU,Final,Telemetry,C,Routes,Control,Open,OpenHopper,OpenReceiver,true);std::lock_guard<std::mutex>L(Mutex);ForeignCentres=LatestCentres;Points=std::move(Final);Time=GPU.time();Angle=PhysicalAngle();Wall=Active;Count(Points,WH,RH,MX,CountMin,CountMax,&Telemetry);OpenSuppliers=Open;HopperOpen=OpenHopper;ReceiverOpen=OpenReceiver;++Generation;}
       {std::lock_guard<std::mutex>L(Mutex);Publish(EPlantExecutionState::Paused);}LastPublish=Now;
      }
      EmptyDeadline=std::chrono::steady_clock::now();WasPaused=true;std::this_thread::sleep_for(std::chrono::milliseconds(5));continue;
     }
     const bool RefreshReceiverAir=PressureState.discharge_air_fitted&&(WasPaused||LastReceiverAirRequested!=Control.ReceiverAirRequested);
     if(WasPaused)EmptyDeadline=std::chrono::steady_clock::now();WasPaused=false;
     auto Begin=std::chrono::steady_clock::now();double S=Control.MixerEnabled?Control.RPM:0,D=Control.Pressure;
     if(!std::isfinite(Control.RPM)||Control.RPM<PlantControl::MinRPM||Control.RPM>PlantControl::MaxRPM)throw std::runtime_error("invalid live RPM");
     bool WantHopper=Control.WeighingOpen,WantReceiver=Control.ReceiverOpen;
     const bool NewPoweredOpening=C.plant_powered_valves&&Control.WeighingOpenRevision>0&&Control.WeighingOpenRevision!=LastPreparationRevision;
     const bool Preparing=GuardOpening&&!Control.ManualWeighingOpen&&C.count>0&&WantHopper&&(!OpenHopper||NewPoweredOpening);
     const bool PurgeChanged=DesiredPurge.enabled!=PressureState.purge.enabled||DesiredPurge.gauge_pa!=PressureState.purge.gauge_pa||DesiredPurge.supplier!=PressureState.purge.supplier;
     if(Control.TransferPressureRevision>0&&(Control.TransferPressureRevision>PressureRevision||Control.TransferPressureRevision<=RejectedTransferPressure)){
      FPlantSimulationSnapshot Current;Telemetry.Publish(Current);
      const bool BatchMatches=Control.PressureCapture==0||(Batch.Snapshot().CaptureRevision==Control.PressureCapture&&Batch.ActiveSupplier()==Control.PressureSource);
      const bool Feeding=Control.TransferPressureId==0;
      const uint32 SourceBit=Control.PressureSource>=0&&Control.PressureSource<6?1u<<Control.PressureSource:0;
      const auto OpeningOrOpen=[&](size_t I){
       if(I>=ValveStates.size())return false;
       const auto& V=ValveStates[I];
       return !V.closed()&&!V.tripped&&std::isfinite(V.angle_rad)&&V.angle_rad>0&&std::isfinite(V.omega_rad_s)&&V.omega_rad_s>=0;
      };
      const bool Healthy=!C.plant_powered_valves||std::none_of(ValveStates.begin(),ValveStates.end(),[](const auto& V){return V.tripped;});
      const bool FeedOpen=(Control.DoseCutoffRevision||Batch.Snapshot().SourceCount>0)&&SourceBit&&Open==SourceBit&&Control.Suppliers==SourceBit&&!OpenHopper&&!Control.WeighingOpen&&
        (!Control.DoseCutoffRevision||(DoseCutoff.State.Armed&&!DoseCutoff.State.Triggered&&!DoseCutoff.State.Cancelled))&&
        (!C.plant_powered_valves||OpeningOrOpen(Control.PressureSource));
      const bool FeedInlet=Control.PressureAtFeedInlet&&C.plant_powered_valves&&SourceBit&&
       Open==0&&Control.Suppliers==0&&PhysicalSupplyMask()==0&&!OpenHopper&&!Control.WeighingOpen&&
       (!Control.DoseCutoffRevision||(!DoseCutoff.State.Triggered&&!DoseCutoff.State.Cancelled));
      const bool Transferring=OpenHopper&&Control.WeighingOpen&&Open==0&&!Control.Suppliers&&
        (!C.plant_powered_valves||PhysicalSupplyMask()==0)&&Current.Transfer.Validity==EPlantValueValidity::Valid&&Current.Transfer.Id==Control.TransferPressureId&&
        Current.Transfer.State!=EPlantTransferState::Complete&&Current.Transfer.State!=EPlantTransferState::Indeterminate&&!Current.Transfer.AdditionalInflowCount&&
        (!C.plant_powered_valves||(OpeningOrOpen(Gates.size())&&(Control.PressureAxis==1||ValveStates[Gates.size()].open())));
      const int32 Inlet=Feeding?Control.PressureSource:6;
      const bool HasControlledInlet=Feeding&&!Inlets.empty();
      const size_t Drive=Gates.size()+2+size_t(FMath::Max(0,Inlet));
      const bool InletReady=!HasControlledInlet||(Inlet>=0&&size_t(Inlet)<Inlets.size()&&Drive<ValveStates.size()&&
       (Control.ProcessInletTargets&(1u<<Inlet))&&(AppliedInletTargets&(1u<<Inlet))&&
       (FeedInlet?OpeningOrOpen(Drive):!ValveStates[Drive].tripped&&(ValveStates[Drive].open()||(Feeding&&InletDose.Current(Control.InletDose.Capture,Inlet)&&ValveStates[Drive].target_rad>0&&std::abs(ValveStates[Drive].angle_rad-ValveStates[Drive].target_rad)<.0026f))));
      const bool Admit=Control.TransferPressureRevision>RejectedTransferPressure&&Control.Running&&BatchMatches&&Healthy&&InletReady&&!OpenReceiver&&!Control.ReceiverOpen&&!PhysicalReceiverOpen()&&
       (!Feeding||!PhysicalHopperOpen())&&
       !DesiredPurge.enabled&&FPlatformTime::Seconds()<=Control.TransferPressureDeadline&&(Feeding?(Control.PressureAtFeedInlet?FeedInlet:FeedOpen):Transferring);
      if(!Admit){
       RejectedTransferPressure=FMath::Max(RejectedTransferPressure,Control.TransferPressureRevision);
       Control.GaugePressurePa=AppliedTargets;Control.SupplierPa=AppliedSources;
      }
     }
     const bool NewPressureRequest=Control.GaugePressureRevision>PressureRevision&&Control.GaugePressureRevision>RejectedTransferPressure;
     const bool PressureChanged=Regulated?(Control.GaugePressurePa!=AppliedTargets||Control.SupplierPa!=AppliedSources||NewPressureRequest):D!=AppliedPressure;
     uint32 Request=Control.Suppliers&All;
     if((Open&(1u<<Batch.ActiveSupplier()))&&!(Request&(1u<<Batch.ActiveSupplier()))&&Batch.Snapshot().CaptureRevision>0&&Batch.Snapshot().SupplyCloseRequestedRevision==0){
      Batch.SupplyCloseRequested(ReadParticles(),GPU.time(),Control.Revision);const auto& B=Batch.Snapshot();
      if(C.plant_powered_valves&&B.SupplyCloseRequestedRevision>0){
       // A guarded/manual close can have a real request with no metering forecast.
       auto& Gate=Batch.WeighingReport().Outlet;
       if(Gate.RequestSeconds<0)Gate.Requested(GPU.time(),FMath::RadiansToDegrees(ValveStates[Batch.ActiveSupplier()].angle_rad),INDEX_NONE,0);
      }
      UE_LOG(LogTemp,Display,TEXT("A_CLOSE_REQUEST_WORKER revision=%lld time=%.9f weighing_kg=%.12g connector_kg=%.12g passed_kg=%.12g"),Control.Revision,GPU.time(),B.CloseRequestedWeighingKg,B.CloseRequestedConnectorKg,B.CloseRequestedPassedKg);
     }
     if(InletStrokeChanged||RefreshReceiverAir||Control.ProcessInletTargets!=AppliedInletTargets||PurgeChanged||PressureChanged||Request!=PreviousRequest||(!Preparing&&WantHopper!=PreviousHopper)||(Preparing&&Control.WeighingOpenRevision!=LastPreparationRevision)||WantReceiver!=PreviousReceiver||((Preparing||Open!=Request||OpenHopper!=WantHopper||OpenReceiver!=WantReceiver)&&std::chrono::duration<double>(Begin-LastControl).count()>.1)){
      std::vector<powder::Grain> BeforePreparedOpen;
      bool ResumingStroke=false;
      double CapturedBaselineTime=GPU.time();
      std::unique_lock<std::mutex> OpeningCommit(Mutex,std::defer_lock);
      if(Control.TransferPressureRevision>PressureRevision&&Control.TransferPressureRevision>RejectedTransferPressure){
       OpeningCommit.lock();
       if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.TransferPressureRevision!=Control.TransferPressureRevision||
          Mailbox.ObservationConnection!=Control.ObservationConnection||!Mailbox.Running)continue;
       if(FPlatformTime::Seconds()>Control.TransferPressureDeadline){RejectedTransferPressure=FMath::Max(RejectedTransferPressure,Control.TransferPressureRevision);continue;}
      }
      if(Preparing){
       BeforePreparedOpen=ReadParticles();
       FPlantSimulationSnapshot CurrentTransfer;Telemetry.Publish(CurrentTransfer);
       ResumingStroke=C.plant_powered_valves&&Control.RequiredABatchRevision==0&&CurrentTransfer.Transfer.Id>0&&
          (PhysicalHopperOpen()||OpenHopper);
       if(ResumingStroke)CapturedBaselineTime=CurrentTransfer.Transfer.StartedSimulationSeconds;
       const bool Continuing=CurrentTransfer.Transfer.Id>0&&CurrentTransfer.Transfer.BaselineKg>0&&
          CurrentTransfer.Transfer.State!=EPlantTransferState::Complete&&
          (CurrentTransfer.Transfer.RemainingKg>0||CurrentTransfer.Transfer.InTransitKg>0);
       WantHopper=Preparation.Evaluate(BeforePreparedOpen,GPU.time(),FPlatformTime::Seconds(),Control,C.plant_powered_valves?PhysicalSupplyMask():Open,Continuing,PressureState.purge.enabled,PressureState.purge_m3s,PressureState.purge.gauge_pa,ResumingStroke);
       if(WantHopper){
        // Linearize the final admission, baseline capture and field upload against Stop/Detach/Cancel.
        // No GPU step occurs between this particle state and the actual opening upload.
        if(!OpeningCommit.owns_lock())OpeningCommit.lock();
        if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
           Mailbox.WeighingOpenRevision!=Control.WeighingOpenRevision||!Mailbox.WeighingOpen||!Mailbox.Running)continue;
        Control.WeighingOpenLeaseUntil=Mailbox.WeighingOpenLeaseUntil; // retain worker cutoff and pressure admission results
        WantHopper=Preparation.Evaluate(BeforePreparedOpen,GPU.time(),FPlatformTime::Seconds(),Control,C.plant_powered_valves?PhysicalSupplyMask():Open,Continuing,PressureState.purge.enabled,PressureState.purge_m3s,PressureState.purge.gauge_pa,ResumingStroke);
        if(WantHopper&&Control.RequiredABatchRevision>0&&(!ValvesClosed()||!Batch.VerifyOpening(BeforePreparedOpen,GPU.time(),Control.RequiredABatchRevision)))
            WantHopper=Preparation.RejectOpening(TEXT("A 배치 ID·총량과 개방 직전 칭량 원료가 일치하지 않습니다."));
       }
      }
      if(WantReceiver&&!OpenReceiver&&Control.AutomaticAction==1){
       auto Before=ReadParticles();if(!OpeningCommit.owns_lock())OpeningCommit.lock();
       if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
          Mailbox.AutomaticActionRevision!=Control.AutomaticActionRevision)continue;
       const bool Ready=ValvesClosed()&&Control.Running&&FPlatformTime::Seconds()<=Control.AutomaticDeadline&&Control.AutomaticActionRevision>0&&
          !OpenHopper&&!Control.WeighingOpen&&Open==0&&Control.Suppliers==0&&
          (Batch.AdditiveScheduled()?(Control.MixerEnabled&&(C.plant_powered_mixer?MixerTargetReady(Control.RPM):LastAppliedRPM==double(float(Control.RPM)))&&LastAppliedRPM>0):(!Control.MixerEnabled&&LastAppliedRPM==0))&&
          SuppliesAtAtmosphere()&&AppliedTargets==FVector::ZeroVector&&!PressureState.purge.enabled&&PressureState.purge_m3s==0;
       if(!Ready||Batch.MixerSnapshot().RejectedRevision==Control.AutomaticActionRevision){
        Batch.RejectDownstream(Control.AutomaticActionRevision,TEXT("수취 개방 취소/만료 또는 실제 밸브·압력·RPM 조건 미확인"));WantReceiver=false;
       }else WantReceiver=Batch.BeginMixerFeed(Before,GPU.time(),Control.AutomaticBatchRevision,Control.AutomaticActionRevision);
      }
      uint32 NextOpen=Open|Request,Closing=Open&~Request;bool NextHopper=OpenHopper||WantHopper,NextReceiver=OpenReceiver||WantReceiver;
      ClosureGuardMask=0;
      if(!C.plant_powered_valves&&(Closing||(OpenHopper&&!WantHopper)||(OpenReceiver&&!WantReceiver))){auto Current=ReadParticles();
       if(OpenReceiver&&!WantReceiver){
        if(powder::plant_supplier_closure_clear(C.plant_data[ReceiverGate],Current,C.radius))NextReceiver=false;
        else if(Gates.size()<31)ClosureGuardMask|=1u<<(Gates.size()+1);
       }
       if(OpenHopper&&!WantHopper){
        if(powder::plant_supplier_closure_clear(C.plant_data[HopperGate],Current,C.radius))NextHopper=false;
        else if(Gates.size()<32)ClosureGuardMask|=1u<<Gates.size();
       }
       for(size_t i=0;i<Gates.size();++i)if(Closing&(uint32(1)<<i)){
       const bool Clear=powder::plant_supplier_closure_clear(C.plant_data[Gates[i]],Current,C.radius);
       if(!Clear)ClosureGuardMask|=1u<<i;
       if(i<6&&Brakes[i].Supported){auto& Brake=Brakes[i];
        Brake.GateOccupancyCount=powder::plant_closure_occupancy(C.plant_data[Gates[i]],Current,C.radius);
        if(!Clear){++Brake.GuardDeferrals;if(Brake.GuardDeferrals==1)UE_LOG(LogTemp,Display,TEXT("FEED_GATE_GUARD supplier=%d revision=%lld time=%.9f occupancy=%d closed=0"),int32(i),Control.Revision,GPU.time(),Brake.GateOccupancyCount);}
        if(!Brake.Applied)continue;
        if(Clear&&Brake.GateClearSimulationSeconds<0){
         Batch.Observe(Current,GPU.time());Brake.GateClearSimulationSeconds=GPU.time();Brake.GateClearPassedKg=(Batch.Snapshot().InitialCount-Batch.Snapshot().InventorySourceCount)*Telemetry.ForSource(Batch.ActiveSupplier());
         UE_LOG(LogTemp,Display,TEXT("FEED_GATE_CLEAR supplier=%d revision=%lld time=%.9f passed_kg=%.12g deferrals=%d"),int32(i),Control.Revision,GPU.time(),Brake.GateClearPassedKg,Brake.GuardDeferrals);
        }
       }
       if(Clear)NextOpen&=~(uint32(1)<<i);
      }}
      if(C.plant_powered_valves){NextOpen=Request;NextHopper=WantHopper;NextReceiver=WantReceiver;}
      if(InletStrokeChanged||RefreshReceiverAir||Control.ProcessInletTargets!=AppliedInletTargets||PurgeChanged||NextOpen!=Open||Request!=PreviousRequest||PressureChanged||NextHopper!=OpenHopper||WantHopper!=PreviousHopper||NextReceiver!=OpenReceiver||WantReceiver!=PreviousReceiver){
       if((InletStrokeChanged&&Control.Running)||(InletDose.Closing&&Control.Running&&Control.ProcessInletTargets!=AppliedInletTargets)||(Control.ProcessInletTargets&~AppliedInletTargets)||(NextOpen&~Open)||(!OpenHopper&&NextHopper)||(!OpenReceiver&&NextReceiver)){
        if(!OpeningCommit.owns_lock())OpeningCommit.lock();
        if(Quit||!Mailbox.Running||Mailbox.Revision!=Control.Revision||EffectiveInlets(Mailbox)!=Control.ProcessInletTargets||
           Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
       }
       if(PurgeChanged&&(DesiredPurge.enabled||DesiredPurge.gauge_pa!=0)){
        if(!OpeningCommit.owns_lock())OpeningCommit.lock();
        if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
           Mailbox.SupplyAPurgeRevision!=Control.SupplyAPurgeRevision||!Mailbox.Running||
           FPlatformTime::Seconds()>Mailbox.SupplyAPurgeLeaseUntil)continue;
       }
       // A target-dose opening and cancellation must have a single ordering at the field upload.
       if(Control.DoseCutoffRevision>0&&(NextOpen&~Open)){
        if(Control.RecoveryRevision>0&&!Batch.RecoveryValid())continue;
        if(!OpeningCommit.owns_lock())OpeningCommit.lock();
        if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
           Mailbox.DoseCutoffRevision!=Control.DoseCutoffRevision||Mailbox.DoseCutoffRequestId!=Control.DoseCutoffRequestId||
           !Mailbox.Running||FPlatformTime::Seconds()>Mailbox.DoseCutoffDeadline||DoseCutoff.Requests(Mailbox)!=Request)continue;
       }
       if(C.plant_powered_valves&&Batch.RecoveryValid()&&((NextOpen&~Open)&(1u<<Batch.ActiveSupplier())))
        Batch.ResetSupplyClosure();
       const bool OpeningEdge=!OpenHopper&&NextHopper;
       if(OpeningEdge&&!ResumingStroke){auto BeforeOpen=Preparing?MoveTemp(BeforePreparedOpen):ReadParticles();Telemetry.Begin(BeforeOpen,GPU.time(),Preparing?Control.WeighingOpenRevision:Control.Revision,PhysicalReceiverOpen());FPlantSimulationSnapshot Captured;Telemetry.Publish(Captured);CapturedBaselineTime=Captured.Transfer.StartedSimulationSeconds;if(C.count>0)Diagnostics.Capture("before_open",GPU,BeforeOpen,Telemetry,C,Routes,Control,Open,OpenHopper,OpenReceiver,true);}
       int NextPhase=NextHopper?1:0;if(NextPhase!=PhaseNow){PhaseNow=NextPhase;StageStart=GPU.time();C.plant_data[4].x=float(PhaseNow);}
       auto NextPressure=PressureState;
       const bool LiveUpload=Control.TransferPressureRevision>PressureRevision&&Control.TransferPressureRevision>RejectedTransferPressure;
       if(Regulated){
        try{
         NextPressure=powder::plant_set_regulated_pressures(C.plant_data,Routes,Reservoirs(Control.GaugePressurePa,Control.SupplierPa),NextOpen,Request,NextHopper,WantHopper,NextReceiver,DesiredPurge,C.plant_powered_valves?&ValveApertures:nullptr,ReceiverPermit());
        }catch(const std::invalid_argument& Error){
         if(!LiveUpload)throw;
         // The solver validates all branches before changing the field. Keep the last field on rejection.
         RejectedTransferPressure=Control.TransferPressureRevision;
         UE_LOG(LogTemp,Warning,TEXT("STAGE_PRESSURE_REJECT revision=%lld reason=%s"),RejectedTransferPressure,UTF8_TO_TCHAR(Error.what()));
         continue;
        }
       }
       else {powder::plant_set_manual_valves(C.plant_data,Routes,D,NextOpen,Request,NextHopper,WantHopper);powder::plant_set_receiver_valve(C.plant_data,NextReceiver);}
       for(size_t I=0;I<Inlets.size();++I){
        auto& Target=C.plant_data[Inlets[I]+1];Target.y=InletFraction(int32(I));Target.z=1;
       }
       if(C.plant_powered_valves)GPU.update_plant_controls(C.plant_data);else GPU.update_plant_field(C.plant_data);
       if(InletDose.Closing&&Control.InletDose.Supplier>=0&&
          ((AppliedInletTargets&~Control.ProcessInletTargets)&(1u<<Control.InletDose.Supplier)))
        UE_LOG(LogTemp,Display,TEXT("V102_CLOSE_UPLOAD capture=%lld source=%d sim=%.9f revision=%lld"),Control.InletDose.Capture,Control.InletDose.Supplier,GPU.time(),Control.Revision);
       AppliedInletTargets=Control.ProcessInletTargets;
       if(C.plant_powered_valves&&DoseCutoff.State.Triggered&&Open!=NextOpen&&(Open&~NextOpen))
        UE_LOG(LogTemp,Display,TEXT("MOTOR_DOSE_CLOSE_UPLOAD supplier=%d sim_s=%.9f mask=%u"),DoseCutoff.State.Supplier,GPU.time(),NextOpen);
       for(int Supplier=0;Supplier<6;++Supplier)if(!C.plant_powered_valves&&!(Open&(1u<<Supplier))&&(NextOpen&(1u<<Supplier)))DoseCutoff.Opened(Supplier,GPU.time());
       for(int Supplier=0;Supplier<6;++Supplier)if(!C.plant_powered_valves&&(Open&(1u<<Supplier))&&!(NextOpen&(1u<<Supplier))){
        if(Brakes[Supplier].Supported)Brakes[Supplier].GateClosedSimulationSeconds=GPU.time();
        DoseCutoff.Closed(Supplier,GPU.time());
        if(Supplier==1)PlantDoseTrace::Write(TEXT("gate_actual_closed"),Supplier,GPU.time(),Published.Sequence,Control.Revision,Batch.Snapshot().CaptureRevision,(Batch.Snapshot().InitialCount-Batch.Snapshot().InventorySourceCount)*Telemetry.ForSource(Batch.ActiveSupplier()),Brakes[Supplier].PredictedSpillKg);
        if(Batch.ActiveSupplier()!=Supplier)continue;
        Batch.SupplyClosed(ReadParticles(),GPU.time(),Control.Revision);const auto& B=Batch.Snapshot();
        UE_LOG(LogTemp,Display,TEXT("FEED_CLOSED_WORKER supplier=%d revision=%lld time=%.9f weighing_kg=%.12g connector_kg=%.12g passed_kg=%.12g additional_kg=%.12g source_count=%d"),Supplier,Control.Revision,GPU.time(),B.ClosedWeighingKg,B.ClosedConnectorKg,B.ClosedPassedKg,B.ClosingExtraKg,B.InventorySourceCount);
       }
       if(!OpenReceiver&&NextReceiver&&Control.AutomaticAction==1)
        UE_LOG(LogTemp,Display,TEXT("MIXER_FEED_OPEN revision=%lld batch=%lld time=%.9f kg=%.12g"),Control.AutomaticActionRevision,Control.AutomaticBatchRevision,GPU.time(),Batch.MixerSnapshot().BaselineKg);
       if(!C.plant_powered_valves&&OpenReceiver&&!NextReceiver){Batch.ReceiverClosed(GPU.time(),Control.Revision);
        UE_LOG(LogTemp,Display,TEXT("MIXER_FEED_CLOSED revision=%lld time=%.9f"),Control.Revision,GPU.time());}
       // Publish settings only after the entire field upload succeeds. No pressure command bypasses this worker.
       LastReceiverAirRequested=Control.ReceiverAirRequested;PressureState=NextPressure;AppliedSources=Control.SupplierPa;AppliedTargets=Control.GaugePressurePa;PressureRevision=Control.Revision;PressureAppliedTime=GPU.time();ValvePressureRevision=-1;
       if(LiveUpload&&OpeningCommit.owns_lock()){ScopedPressureUploadedRevision=Control.TransferPressureRevision;ScopedPressureUploadedPa=AppliedTargets[Control.PressureAxis];}
       if(LiveUpload)UE_LOG(LogTemp,Display,TEXT("STAGE_PRESSURE_APPLIED capture=%lld source=%d axis=%d transfer=%lld revision=%lld time=%.9f applied_pa=%.9g"),
           Control.PressureCapture,Control.PressureSource,Control.PressureAxis,Control.TransferPressureId,Control.TransferPressureRevision,GPU.time(),ScopedPressureUploadedPa);
       PurgeAppliedRevision=Control.Revision;
       if(PurgeChanged)UE_LOG(LogTemp,Display,TEXT("SUPPLY_PURGE supplier=%d applied revision=%lld time=%.9f enabled=%d pressure_pa=%.9g flow_m3s=%.12g"),Control.SupplyPurgeSupplier,PurgeAppliedRevision,GPU.time(),PressureState.purge.enabled,PressureState.purge.gauge_pa,PressureState.purge_m3s);
       OpenReceiver=NextReceiver;PreviousReceiver=WantReceiver;Open=NextOpen;OpenHopper=NextHopper;PreviousHopper=WantHopper;PreviousRequest=Request;AppliedPressure=D;
       if(Diagnostics.Enabled){auto Applied=ReadParticles();if(C.count>0)Diagnostics.Capture("control_applied",GPU,Applied,Telemetry,C,Routes,Control,Open,OpenHopper,OpenReceiver,true);}
      }
      if(Preparing&&NextHopper&&WantHopper){
       Preparation.Opened(CapturedBaselineTime,GPU.time());
       UE_LOG(LogTemp,Display,TEXT("FEED_READY_OPEN revision=%lld supply_confirmed=%.9f baseline=%.9f applied_open=%.9f residual=%d stable=%.9f"),Control.WeighingOpenRevision,Preparation.Snapshot().SupplyConfirmedSimulationSeconds,CapturedBaselineTime,GPU.time(),Preparation.Snapshot().SupplyResidualCount,Preparation.Snapshot().StableSeconds);
      }
      LastControl=Begin;LastPreparationRevision=Control.WeighingOpenRevision;
     }
     std::unique_lock<std::mutex> MixerCommit(Mutex,std::defer_lock);
     if(Control.MixerEnabled&&Control.AutomaticAction==2&&AuthorizedMixerRevision!=Control.AutomaticActionRevision){
      auto Before=ReadParticles();MixerCommit.lock();
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
         Mailbox.AutomaticActionRevision!=Control.AutomaticActionRevision)continue;
      const bool Ready=ValvesClosed()&&Control.Running&&FPlatformTime::Seconds()<=Control.AutomaticDeadline&&Control.AutomaticActionRevision>0&&
         !OpenReceiver&&!Control.ReceiverOpen&&!OpenHopper&&!Control.WeighingOpen&&Open==0&&Control.Suppliers==0&&
         Control.RPM>0&&Control.RPM<=PlantControl::MaxRPM&&SuppliesAtAtmosphere()&&AppliedTargets==FVector::ZeroVector&&!PressureState.purge.enabled;
      if(!Ready||Batch.MixerSnapshot().RejectedRevision==Control.AutomaticActionRevision||
         !Batch.AdmitMixerStart(Before,GPU.time(),Control.AutomaticBatchRevision,Control.AutomaticActionRevision)){
       Batch.RejectDownstream(Control.AutomaticActionRevision,TEXT("혼합 시작 취소/만료 또는 전량 투입·실제 닫힘 미확인"));S=0;
      }else{AuthorizedMixerRevision=Control.AutomaticActionRevision;
       UE_LOG(LogTemp,Display,TEXT("MIXER_START_ADMITTED revision=%lld close_revision=%lld time=%.9f rpm=%.9g"),AuthorizedMixerRevision,Batch.MixerStartSnapshot().CloseRevision,GPU.time(),S);}
     }
     // The start token survives additive routing. A speed edit never admits a motor start.
     bool ApplySpeed=false;
     if(Control.SpeedRevision>0&&Control.SpeedRevision>FMath::Max(SpeedApplied,SpeedRejected)){
      if(!MixerCommit.owns_lock())MixerCommit.lock();
      if(Quit||Mailbox.Revision!=Control.Revision||Mailbox.ObservationConnection!=Control.ObservationConnection||
         Mailbox.SpeedRevision!=Control.SpeedRevision||Mailbox.MixRun!=Control.MixRun)continue;
      ApplySpeed=Control.Running&&Control.MixerEnabled&&Control.AutomaticMixClock&&Control.MixRun>0&&
       Control.MixRun==AuthorizedMixerRevision&&LastAppliedRPM>0&&GPU.time()<Control.MixEndSeconds&&
       FPlatformTime::Seconds()<=Control.SpeedDeadline&&std::isfinite(Control.SpeedRPM)&&Control.SpeedRPM>0&&Control.SpeedRPM<=PlantControl::MaxRPM;
      if(ApplySpeed){S=Control.SpeedRPM;SpeedTime=GPU.time();SpeedAngle=PhysicalAngle();}
      else SpeedRejected=Control.SpeedRevision;
     }
     int StepCount=ForeignPair?ForeignStepCount:16;
     if(Fault.Pending()||Fault.Active()||Fault.RestorePending){
      std::unique_lock<std::mutex> Commit(Mutex,std::defer_lock);
      if(!MixerCommit.owns_lock())Commit.lock();
      if(Mailbox.Revision!=Control.Revision||Mailbox.ExceptionBatch!=Control.ExceptionBatch||Mailbox.ObservationConnection!=Control.ObservationConnection)continue;
      Fault.Scope(Batch,GPU.time());
      ApplyFaultProtection();
      const int I=Fault.Event.Supplier;
      // Recompute from the currently admitted nominal targets, also on expiry/cancellation.
      const auto Effective=Boundary(AppliedTargets,AppliedSources);
      const bool GasChanged=PressureState.applied.source(I)!=Effective.source(I);
      const float OldDrive=C.plant_data[HopperGate+1].y;
      if(GasChanged){
       PressureState=powder::plant_set_regulated_pressures(C.plant_data,Routes,Effective,Open,Open,OpenHopper,OpenHopper,OpenReceiver,PressureState.purge,C.plant_powered_valves?&ValveApertures:nullptr,ReceiverPermit());
       PressureAppliedTime=GPU.time();ValvePressureRevision=-1;
      }
      if(!Fault.Pressure())DriveTarget();
      if(GasChanged||OldDrive!=C.plant_data[HopperGate+1].y){
       if(C.plant_powered_valves)GPU.update_plant_controls(C.plant_data);else GPU.update_plant_field(C.plant_data);
      }
      ObserveFault();Fault.RestorePending=false;
      if(Fault.Active()){
       const double Steps=(Fault.Event.DurationSeconds-(GPU.time()-Fault.Event.TriggerSeconds))/C.dt;
       StepCount=FMath::CeilToInt(FMath::Clamp(Steps,1.,double(StepCount)));
      }
     }
     const auto SolveStart=std::chrono::steady_clock::now();
     const double BeforeGasStep=GPU.time();
     GPU.advance(StepCount,float(S),false);CompletedSeconds=GPU.time();
     const auto NewLoad=GPU.plant_weighing_load();
     if(NewLoad.sample_seconds!=LoadCell.sample_seconds)LoadSampleUtc=FDateTime::UtcNow();
     LoadCell=NewLoad;
     const auto SolveTime=std::chrono::steady_clock::now()-SolveStart;MixerState=GPU.plant_mixer_state();
     const double ActualRPM=C.plant_powered_mixer?(MixerState.stopped()?0.:MixerState.rpm()):double(float(S));
     bool RefreshGas=false;
     if(C.plant_powered_valves){
      auto PreviousValves=ValveStates;ValveStates=GPU.plant_valve_states();
      const auto wh=Gates.size();
      RefreshGas=PreviousValves[wh].tripped!=ValveStates[wh].tripped||PreviousValves[Gates.size()+1].tripped!=ValveStates[Gates.size()+1].tripped;
      for(size_t I=0;I<Gates.size();++I){
       if(!ValveStates[I].tripped&&!ValveStates[I].closed()&&(Open&(1u<<I)))DoseCutoff.Opened(int(I),GPU.time());
       if(!PreviousValves[I].closed()&&ValveStates[I].closed()&&!ValveStates[I].tripped){DoseCutoff.Closed(int(I),GPU.time());if(Batch.ActiveSupplier()==int(I))Batch.SupplyClosed(ReadParticles(),GPU.time(),Control.Revision);}
      }
      if(!PreviousValves[Gates.size()+1].closed()&&ValveStates[Gates.size()+1].closed())Batch.ReceiverClosed(GPU.time(),Control.Revision);
      for(size_t I=0;I<ValveStates.size();++I){const auto& V=ValveStates[I];if(std::abs(V.angle_rad-LastValveAngles[I])>.002||(V.closed()&&LastValveAngles[I]!=0)||(V.open()&&LastValveAngles[I]!=V.angle_rad)){RefreshGas=true;}}
      if(RefreshGas){for(size_t I=0;I<ValveStates.size();++I){ValveApertures[I]=ValveStates[I].aperture();LastValveAngles[I]=ValveStates[I].angle_rad;}
      }
     }
     if(PressureState.discharge_air_fitted){
      const bool WantVacuum=AppliedTargets.Z<0&&!OpenReceiver&&!PhysicalReceiverOpen()&&ReceiverPermit().healthy;
      RefreshGas|=VacuumIsolation.advance(GPU.time()-BeforeGasStep,WantVacuum);
     }
     if(Regulated&&RefreshGas){
      auto LastReceiverPa=PressureState.applied.receiver;
      PressureState=powder::plant_set_regulated_pressures(C.plant_data,Routes,Boundary(AppliedTargets,AppliedSources),Open,Open,OpenHopper,OpenHopper,
         OpenReceiver,PressureState.purge,C.plant_powered_valves?&ValveApertures:nullptr,ReceiverPermit());
      if(Fault.Active()&&!Fault.Pressure())DriveTarget();
      if(C.plant_powered_valves)GPU.update_plant_controls(C.plant_data);else GPU.update_plant_field(C.plant_data);
      if(LastReceiverPa!=PressureState.applied.receiver)PressureAppliedTime=GPU.time();
      ValvePressureRevision=-1;
     }
     ObserveFault();
     if(ApplySpeed){SpeedRPM=Control.RPM=Control.SpeedRPM;SpeedRun=Control.MixRun;SpeedApplied=Control.SpeedRevision;}
     Batch.ObserveMix(GPU.time(),Control.AutomaticMixClock&&!MixerState.tripped,ActualRPM);
     for(int Supplier=0;Supplier<6;++Supplier){auto& Brake=Brakes[Supplier];auto& BrakeControl=BrakeControls[Supplier];auto& BrakePendingRevision=BrakePendingRevisions[Supplier];
      if(!Brake.Supported||BrakePendingRevision<=0)continue;
      Brake.Applied=BrakeControl.enabled;Brake.AppliedRevision=BrakePendingRevision;Brake.AppliedSimulationSeconds=GPU.time();BrakePendingRevision=0;
      auto Current=ReadParticles();Batch.Observe(Current,GPU.time());Brake.BrakeAppliedPassedKg=(Batch.Snapshot().InitialCount-Batch.Snapshot().InventorySourceCount)*Telemetry.ForSource(Batch.ActiveSupplier());
      PlantDoseTrace::Write(TEXT("brake_applied"),Supplier,GPU.time(),Published.Sequence,Control.Revision,Batch.Snapshot().CaptureRevision,Brake.BrakeAppliedPassedKg,Brake.PredictedSpillKg);
      UE_LOG(LogTemp,Display,TEXT("FEED_BRAKE_APPLIED supplier=%d revision=%lld time=%.9f enabled=%d lower_z=%.9g tau=%.9g passed_kg=%.12g"),Supplier,Brake.AppliedRevision,GPU.time(),Brake.Applied,Brake.LowerFaceMetres,Brake.ResponseTimeSeconds,Brake.BrakeAppliedPassedKg);
     }
     if(!HasAppliedRPM||LastRPMRevision!=Control.Revision||LastMotorCommandRPM!=double(float(S))||(LastAppliedRPM!=0&&ActualRPM==0)){
      LastRPMRevision=Control.Revision;LastRPMApplicationTime=GPU.time();LastRPMStartAngle=PhysicalAngle();
      if(HasAppliedRPM&&LastAppliedRPM!=0&&ActualRPM==0)
       UE_LOG(LogTemp,Display,TEXT("MIXER_RPM_ZERO_APPLIED revision=%lld time=%.9f"),LastRPMRevision,LastRPMApplicationTime);
     }
     LastMotorCommandRPM=double(float(S));LastAppliedRPM=ActualRPM;HasAppliedRPM=true;
     if(S>0&&ActualRPM>0&&!MixerState.tripped&&Control.AutomaticAction==2&&AuthorizedMixerRevision==Control.AutomaticActionRevision){
      const bool First=Batch.MixerStartSnapshot().MixerAppliedRevision!=AuthorizedMixerRevision;
      Batch.MixerApplied(GPU.time(),AuthorizedMixerRevision,LastAppliedRPM);
      if(First)UE_LOG(LogTemp,Display,TEXT("MIXER_RPM_APPLIED revision=%lld time=%.9f rpm=%.9g"),AuthorizedMixerRevision,GPU.time(),LastAppliedRPM);
     }
     if(MixerCommit.owns_lock())MixerCommit.unlock();
     bool DoseObserved=false,DoseTriggered=false;
     std::vector<powder::Grain> DosePoints,DoseVelocity;
     if(DoseCutoff.State.Armed&&!DoseCutoff.State.Triggered&&!DoseCutoff.State.Cancelled&&
        DoseCutoff.State.Supplier>=0&&(Open&(1u<<DoseCutoff.State.Supplier))){
      DosePoints=ReadParticles();DoseObserved=true;
      Batch.Observe(DosePoints,GPU.time());
      DoseVelocity=PowderVelocities();
      FPlantFeedPreparation::FClosingForecast Forecast;
      if(C.plant_powered_valves){
       const int32 Supplier=DoseCutoff.State.Supplier;
       const auto& Drive=C.valve_drive_at(Gates[Supplier]);
       if(!InletDose.Current(Batch.Snapshot().CaptureRevision,Supplier))Forecast=Preparation.ForecastClosing(Supplier,DoseVelocity,ValveStates[Supplier],Drive,C.dt);
      }else ObserveBrake(DosePoints,DoseVelocity,GPU.time(),DoseCutoff.State.Supplier);
      // Linearize the one-shot decision against stop/reset/detach mailbox updates. No actor/UI calls here.
      std::lock_guard<std::mutex> Commit(Mutex);
      if(!Quit&&Mailbox.Revision==Control.Revision&&Mailbox.ObservationConnection==Control.ObservationConnection&&
         Mailbox.DoseCutoffRevision==Control.DoseCutoffRevision&&Mailbox.Running){
       const auto& B=Batch.Snapshot();const auto& Brake=Brakes[DoseCutoff.State.Supplier];
       if(C.plant_powered_valves){
        const int32 I=Batch.ActiveSupplier();
        const auto& Valve=ValveStates[I];
        if(Valve.tripped)DoseCutoff.Fault(TEXT("공급 전동 밸브 과부하 · 닫힘 미확인"));
        else if(!InletDose.Current(B.CaptureRevision,I)&&!Forecast.Valid)DoseCutoff.Fault(TEXT("공급 밸브 닫기 예측의 위치·속도·구동 상태 미확인"));
        else if(!B.Valid||B.ForeignCount||!Batch.Recovery.ForeignIds.IsEmpty()||
                !ValveStates[Gates.size()].closed()||ValveStates[Gates.size()].tripped)
         DoseCutoff.Fault(TEXT("공급원·통과 입자 또는 칭량 출구 닫힘 미확인"));
        else if(!B.UnknownCount||InletDose.Current(B.CaptureRevision,I)){
         // WH scale and the V102 encoder can isolate V101 even while another ID is being located.
         const auto& PassedIds=Batch.Recovery.Materials[I].PassedIds;
         const int32 Passed=PassedIds.Num();double PassedKg=0;
         TOptional<bool> CountCutoff;
         if(InletDose.Current(B.CaptureRevision,I)){
          CountCutoff=InletDose.Delivered;
          PassedKg=B.WeighingCount*Telemetry.ForSource(I);
          Forecast={}; // V101 is transport isolation. Only WH delivery releases it.
          if(InletDose.Fault)DoseCutoff.Fault(*InletDose.Reason);
         }else for(int32 Id:PassedIds)PassedKg+=Telemetry.ForId(Id);
         DoseTriggered=DoseCutoff.ObserveMotor(PassedKg,Forecast.Kg,B.InventorySourceCount,GPU.time(),FPlatformTime::Seconds(),Published.Sequence+1,CountCutoff);
         if(DoseTriggered)Batch.WeighingReport().Outlet.Requested(GPU.time(),FMath::RadiansToDegrees(Valve.angle_rad),Forecast.Count,Forecast.Kg);
         if(DoseTriggered)UE_LOG(LogTemp,Display,TEXT("V101_CLOSE capture=%lld source=%d sim=%.9f v101_deg=%.6f v102_deg=%.6f load_kg=%.12g load_s=%.9f passed_ids=[%s] passed_kg=%.12g expected_extra_kg=%.12g expected_count=%d predicted_ids=[%s] wh_count=%d connector_count=%d supply_pa=%.9g wh_pa=%.9g"),
             B.CaptureRevision,I,GPU.time(),FMath::RadiansToDegrees(Valve.angle_rad),Inlets.empty()?0.:FMath::RadiansToDegrees(ValveStates[Gates.size()+2+I].angle_rad),
             LoadCell.kg,LoadCell.sample_seconds,*FString::JoinBy(PassedIds,TEXT(","),[](int32 Id){return FString::FromInt(Id);}),PassedKg,Forecast.Kg,Forecast.Count,*FString::JoinBy(Forecast.Ids,TEXT(","),[](int32 Id){return FString::FromInt(Id);}),B.WeighingCount,B.ConnectorCount,PressureState.applied.source(I),PressureState.applied.weighing);
         if(DoseTriggered&&Forecast.FirstId>=0){
          const auto& Position=DosePoints[Forecast.FirstId];const auto& Velocity=DoseVelocity[Forecast.FirstId];
          UE_LOG(LogTemp,Display,TEXT("MOTOR_DOSE_APPROACH id=%d sim_s=%.9f xyz=(%.9f,%.9f,%.9f) velocity_m_s=(%.9f,%.9f,%.9f) dt_s=%.9g"),Forecast.FirstId,GPU.time(),Position.x,Position.y,Position.z,Velocity.x,Velocity.y,Velocity.z,C.dt);
         }
         if(DoseTriggered)UE_LOG(LogTemp,Display,TEXT("MOTOR_DOSE_CLOSE supplier=%d capture=%lld sim_s=%.9f angle_rad=%.9f omega=%.9f confirmed=%d predicted=%d candidate=%d eta_s=%.9g window_s=%.9g"),
          I,B.CaptureRevision,GPU.time(),Valve.angle_rad,Valve.omega_rad_s,Passed,Forecast.Count,Forecast.FirstId,Forecast.ArrivalSeconds,Forecast.WindowSeconds);
        }
       }
       else if(Brake.Valid)DoseTriggered=DoseCutoff.Observe((B.WeighingCount+B.ConnectorCount)*Telemetry.ForSource(Batch.ActiveSupplier()),
          Brake.PredictedSpillKg,B.InventorySourceCount,GPU.time(),FPlatformTime::Seconds(),Published.Sequence+1);
       else DoseCutoff.ObservationUnavailable();
       if(DoseTriggered)PlantDoseTrace::Write(TEXT("worker_cutoff"),DoseCutoff.State.Supplier,GPU.time(),Published.Sequence+1,
         Control.Revision,B.CaptureRevision,DoseCutoff.State.PassedKg,DoseCutoff.State.SpillKg,DoseCutoff.State.EstimatedKg,0,DoseCutoff.State.RequestId.ToString());
      }
     }
     // A pressure upload and this sample share the solver clock. Never use pending boundary settings.
     const auto& Target=Control.InletDose;
     if(PurgeSupported&&C.plant_powered_valves&&C.count&&Target.Capture>0&&Target.Supplier>=0&&size_t(Target.Supplier)<Inlets.size()&&
        Target.Supplier<6&&InletDose.Current(Batch.Snapshot().CaptureRevision,Batch.ActiveSupplier())&&!Batch.Snapshot().DoseFinalized&&
        (DoseObserved||Batch.Snapshot().SupplyCloseRequestedRevision>0||InletDose.Holding||InletDose.Closing||Control.RecoveryRevision>0)){
      const int I=Target.Supplier;
      if(!DoseObserved){DosePoints=ReadParticles();DoseVelocity=PowderVelocities();Batch.Observe(DosePoints,GPU.time());DoseObserved=true;}
      const double Before=InletDose.OpeningDegrees;const bool Failed=InletDose.Fault,WasClosing=InletDose.Closing;
      const bool Safe=Control.Running&&!Control.WeighingOpen&&ValveStates[Gates.size()].closed()&&
          !ValveStates[Gates.size()].tripped&&(RequestedInlets&(1u<<I))&&(Open&(1u<<I));
      InletDose.Observe(C,Inlets[I],ValveStates[I],ValveStates[Gates.size()+2+I],
          LoadCell,GPU.time(),Batch,Telemetry,Preparation,TransferSettings,DosePoints,Safe,DoseTriggered);
      // Only the effective target on the next mailbox read can apply this decision.
      // Stop, disconnect and explicit recovery invalidate its scope before the upload.
      DoseTriggered|=Before!=InletDose.OpeningDegrees||Failed!=InletDose.Fault||WasClosing!=InletDose.Closing;
     }
     // Sample the just-completed particle step before any service can finalize this dose.
     if(Fault.Pending())Fault.Scope(Batch,GPU.time());
     if(Fault.Pending()&&Fault.Event.Capture){
      if(!DoseObserved){auto Current=ReadParticles();Batch.Observe(Current,GPU.time());}
      std::lock_guard<std::mutex> Commit(Mutex);
      if(Mailbox.ExceptionBatch==Fault.Event.BatchId&&Mailbox.ObservationConnection==Control.ObservationConnection&&Mailbox.Running){
       const int I=Fault.Event.Supplier;
       const double RequestPa=AppliedSources.IsValidIndex(I)?AppliedSources[I]:AppliedTargets.X;
       ApplyFaultProtection();
       Fault.Sample(Batch,GPU.time(),Fault.Pressure()?RequestPa:(Control.WeighingOpen?90.:0.),
         Fault.Pressure()?PressureState.applied.source(I):FMath::RadiansToDegrees(ValveStates[Gates.size()].angle_rad));
      }
     }
     if(C.count&&!DoseObserved&&!Fault.Pending()&&PhysicalHopperOpen()&&Batch.Snapshot().Valid&&
        Batch.Snapshot().CaptureRevision>0&&!Batch.Snapshot().DoseFinalized){
      Batch.ObserveTransitArrivals(PowderPositions());
     }
     // Equipment-only mode advances real drive dynamics at wall-clock 1x; never dispatch particles.
     if(!ForeignPair&&C.count==0){EmptyDeadline+=std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(16*double(C.dt)));std::this_thread::sleep_until(EmptyDeadline);}
     if((C.count||ForeignPair) && (C.simplified_plant || PaceReference.GetValueOnAnyThread()!=0)){
      const float duty=FMath::Clamp(SimplifiedDuty.GetValueOnAnyThread(),.1f,.9f);
      const double rest=std::chrono::duration<double>(SolveTime).count()*(1./duty-1.);
      auto deadline=SolveStart+SolveTime+std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(rest));
      std::this_thread::sleep_until(deadline);
     }
     const double LoopSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-Begin).count();
     Active+=LoopSeconds;
     if(ForeignPair){
      // Bound the time between real sensor samples, including GPU duty-cycle rest.
      // Change only how many fixed physics steps we group before reading controls.
      const double TargetSteps=.15*StepCount/FMath::Max(LoopSeconds,1.e-6);
      ForeignStepCount=int(FMath::Clamp(TargetSteps,1.,double(FMath::Min(16,StepCount*2))));
     }
     if(PhaseNow==0||(PhaseNow==1&&!WantHopper))StageStart=GPU.time(); // An intentional closed supply is not a timeout.
     // Empty equipment publishes every 16 ms batch so 60 fps rendering gets fresh shaft angles.
     const bool FaultEventChanged=Fault.Event.Status!=Published.ExceptionTest.Status||
      Fault.Event.FirstChangeSeconds!=Published.ExceptionTest.FirstChangeSeconds;
     if(C.count==0||DoseTriggered||FaultEventChanged||std::chrono::duration<double>(std::chrono::steady_clock::now()-LastPublish).count()>.1){
      auto Next=DoseObserved?std::move(DosePoints):ReadParticles();auto Velocities=DoseObserved?std::move(DoseVelocity):PowderVelocities();Batch.Observe(Next,GPU.time());ObserveBrake(Next,Velocities,GPU.time());ObserveResidual(Next);
      if(PurgeSupported&&C.count>0)BendDiagnostics.Capture(GPU,Next,Velocities,Preparation,C,Routes,PressureState,Control.Revision,SupplyResidual[1]);Telemetry.Observe(Next,GPU.time(),PhysicalHopperOpen(),PhysicalReceiverOpen());int W,H,M;Count(Next,W,H,M,CountMin,CountMax,&Telemetry);
      if(C.count>0)Diagnostics.Capture("sample",GPU,Next,Telemetry,C,Routes,Control,Open,OpenHopper,OpenReceiver);
      {std::lock_guard<std::mutex>L(Mutex);ForeignCentres=LatestCentres;Points=std::move(Next);Time=GPU.time();Angle=PhysicalAngle();Wall=Active;WH=W;RH=H;MX=M;Phase=PhaseNow;OpenSuppliers=Open;HopperOpen=OpenHopper;ReceiverOpen=OpenReceiver;++Generation;Publish(EPlantExecutionState::Running);}
      // Manual valve operation may intentionally retain material indefinitely.
      LastPublish=std::chrono::steady_clock::now();
     }
    }
   }catch(const std::exception&E){std::lock_guard<std::mutex>L(Mutex);Error=E.what();Fault.Finish(TEXT("cancelled"),TEXT("해석 작업자 오류"),CompletedSeconds);Published.ExceptionTest=Fault.Event;
    Published.ExceptionTest.ReadingValid=false;Published.PressureExceptionSupported=false;Published.ValveExceptionSupported=false;OfferReply.notify_all();
    Published.Error=UTF8_TO_TCHAR(E.what());Published.Validity=EPlantValueValidity::Error;Published.AppliedPressureValid=false;Published.SupplyAPurge.Valid=false;Published.SupplyABrake.Valid=false;Published.SupplyBBrake.Valid=false;Published.SupplyCBrake.Valid=false;Published.SupplyDBrake.Valid=Published.SupplyEBrake.Valid=Published.SupplyFBrake.Valid=false;Published.SupplyBPurge.Valid=false;Published.SupplyCPurge.Valid=false;Published.SupplyDPurge.Valid=Published.SupplyEPurge.Valid=Published.SupplyFPurge.Valid=false;Published.SupplyABatch.Valid=false;Published.MixerFeed.Valid=false;Published.Execution=EPlantExecutionState::Fault;Published.UpdatedUtc=FDateTime::UtcNow();Published.PublishedWallSeconds=FPlatformTime::Seconds();++Published.Sequence;}
  });
 }
 ~FPlantRuntime(){{std::lock_guard<std::mutex>L(Mutex);Quit=true;Mailbox.WeighingOpen=false;Mailbox.WeighingOpenRevision=0;Mailbox.SupplyAPurgeEnabled=false;Mailbox.SupplyAPurgeGaugePa=0;Mailbox.SupplyAPurgeRevision=0;}if(Thread.joinable())Thread.join();}
};
APowderPlantTest::APowderPlantTest(){PrimaryActorTick.bCanEverTick=true;RootComponent=CreateDefaultSubobject<USceneComponent>(TEXT("Root"));}
APowderPlantTest::~APowderPlantTest(){Stop();}
void APowderPlantTest::Stop(){delete DemoRuntime;DemoRuntime=nullptr;delete Runtime;Runtime=nullptr;}
void APowderPlantTest::CacheRotor()
{
 Rotor.Empty();
 for(TActorIterator<AActor> It(GetWorld());It;++It){
  const FString N=It->GetActorNameOrLabel();
  // Revised imports explicitly identify the complete rotating assembly. Keep
  // the name fallback for older maps, but never rotate tagged static shaft seals.
  const bool Legacy=!It->ActorHasTag(TEXT("PlantMixerStatic"))&&N.StartsWith(TEXT("MX-301_"))&&
   (N.Contains(TEXT("Paddle"))||N.Contains(TEXT("Shaft")))&&!N.Contains(TEXT("Drive"))&&!N.Contains(TEXT("Support"));
  if(It->ActorHasTag(TEXT("PlantMixerRotor"))||Legacy){
   FPlantRotorVisual V;V.Actor=*It;V.Initial=It->GetActorTransform();
   if(auto* Root=It->GetRootComponent())Root->SetMobility(EComponentMobility::Movable);
   Rotor.Add(V);
  }
 }
}
bool APowderPlantTest::SetInitialParticleCounts(const TArray<int32>& Counts,FString& Reason){
 return SetParticleSimulationSettings(Counts,SimulationMode,Reason);
}
bool APowderPlantTest::SetParticleSimulationSettings(const TArray<int32>& Counts,EPlantSimulationMode Mode,FString& Reason){
 if(DemoRealtime){Reason=TEXT("입자 수 설정은 OpenCL 공정 레벨에서 사용하세요.");return false;}
 if(Mode!=EPlantSimulationMode::Formal&&Mode!=EPlantSimulationMode::Simplified){Reason=TEXT("시뮬레이션 방식을 다시 선택하세요.");return false;}
 try{
  FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/DataDirectory);float Radius=ParticleRadiusM;TArray<int32> OldCounts,Ids;
  auto Data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
  TArray<float> Radii;std::array<float,6> SupplierRadii{};
  auto Charge=PrepareCharge(Root,int32(powder::plant_supplier_gates(Data).size()),NextChargeDiameterMm,&Counts,Radius,OldCounts,Ids,Radii,SupplierRadii);
  if(!Charge.empty()){
   powder::GranularConfig Config;Config.plant=true;Config.plant_data=std::move(Data);Config.radius=Radius;Config.count=unsigned(Charge.size());
   Config.plant_particle_radii.assign(Radii.begin(),Radii.end());powder::validate_granular_initial(Config,Charge);
  }
  InitialParticleCountsOverride=Counts;OverrideParticleCounts=true;SimulationMode=Mode;
  if(Mode!=EPlantSimulationMode::Simplified)RequestedForeignCharge=EPlantForeignCharge::None;
  ComputeBackend=EPlantComputeBackend::OpenCL;ResetSimulation();Reason=Error;return Error.IsEmpty();
 }catch(const std::exception& E){Reason=UTF8_TO_TCHAR(E.what());return false;}
}
void APowderPlantTest::ApplySimulationFrameRate(){
 if(!HasActorBegunPlay())return;
 if(auto* FPS=IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))){
  const bool bUse60FPS = !DemoRealtime && (ParticleCount == 0 || SimulationMode == EPlantSimulationMode::Simplified);
  AppliedMaxFPS = bUse60FPS ? 60.f : 30.f;
  FPS->Set(AppliedMaxFPS,ECVF_SetByCode);
 }
}
void APowderPlantTest::ResetSimulation(){if(DemoRealtime){ResetDemoSimulation();return;}
 // Create the solver and publish its initial inventory, without taking a physics step.
 AwaitingOperationStart=GetWorld()&&GetWorld()->IsGameWorld()&&SectionTest==0&&
     UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName())==ProcessPlantBinding::LowPolyMap;
 HasOperatedSinceInitialCharge=!AwaitingOperationStart;
 if(AwaitingOperationStart)Running=false;
 AutomaticCancelStopPending=false;ControlTargets=FPlantControlTargets();++SnapshotEpoch;InitialSupplierCounts.Empty();Stop();Error.Empty();ParticleCount=0;PhysicalSeconds=ActualRate=0;Generation=0;CurrentPhase=0;AppliedSupplierMask=0;WeighingHopperOpen=AppliedHopperOpen=false;ReceiverOpen=AppliedReceiverOpen=MixerEnabled=false;InWeighingHopper=InReceiver=InMixer=0;try{
  InitializeSuppliers();for(int i=0;i<SupplierOpen.Num();++i)SupplierOpen[i]=false;
  if(!std::isfinite(FixedDt)||FixedDt<1e-6||FixedDt>2.5e-5||ContactIterations<4||ContactIterations>32||!std::isfinite(StageTimeoutSeconds)||StageTimeoutSeconds<=0)throw std::runtime_error("invalid plant test controls");
  powder::plant_discharge_ready(0,1,0,MinimumReceiverFraction,ReceiverTransferSeconds);
  FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/DataDirectory);
  std::array<float,6> SupplierRadii{};TArray<int32> SupplierById;
  auto P=PrepareCharge(Root,SupplierOpen.Num(),NextChargeDiameterMm,
   OverrideParticleCounts ? &InitialParticleCountsOverride : nullptr,
   ParticleRadiusM,InitialSupplierCounts,SupplierById,LoadedRadiiM,SupplierRadii);
  LoadedForeignCharge=SimulationMode==EPlantSimulationMode::Simplified&&HasActorBegunPlay() ? RequestedForeignCharge : EPlantForeignCharge::None;
  for(const auto& comp:ForeignMeshes)if(comp)comp->DestroyComponent();
  ForeignMeshes.Reset();
  if(LoadedForeignCharge!=EPlantForeignCharge::None){
   auto* asset=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Sphere.Sphere"));
   if(!asset||asset->GetBounds().BoxExtent.X<=0)throw std::runtime_error("sphere mesh missing");
   const float scale=100.f*PlantForeignCharge::RadiusM/asset->GetBounds().BoxExtent.X;
   for(int i=0;i<PlantForeignCharge::Count;++i){
    auto* comp=NewObject<UStaticMeshComponent>(this);
    comp->SetupAttachment(RootComponent);comp->SetMobility(EComponentMobility::Movable);
    comp->SetCollisionEnabled(ECollisionEnabled::NoCollision); // Contact is solved with the powder in OpenCL.
    comp->SetStaticMesh(asset);comp->SetWorldScale3D(FVector(scale));comp->SetVisibility(false);comp->SetCastShadow(false);
    comp->RegisterComponent();AddInstanceComponent(comp);ForeignMeshes.Add(comp);
    if(auto* mat=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/Particles/M_BulkFlow.M_BulkFlow"))){
     if(auto* mid=comp->CreateDynamicMaterialInstance(0,mat))mid->SetVectorParameterValue(TEXT("Tint"),FLinearColor(.95,.65,.04));
    }
   }
  }
  ParticleCount=int32(P.size());int Types=0;for(auto A:P)Types=FMath::Max(Types,int(A.w)+1);
  while(Groups.Num()<Types){auto*G=NewObject<UInstancedStaticMeshComponent>(this);G->SetupAttachment(RootComponent);G->SetCollisionEnabled(ECollisionEnabled::NoCollision);G->SetCastShadow(false);G->RegisterComponent();AddInstanceComponent(G);Groups.Add(G);}
  auto*Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/Particles/SM_GrainSphere.SM_GrainSphere"));if(!Mesh)Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Sphere.Sphere"));auto*Mat=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/Particles/M_BulkFlow.M_BulkFlow"));FLinearColor Colors[3]{FLinearColor(.9,.025,.01),FLinearColor(.01,.2,.9),FLinearColor(.9,.7,.01)};
  for(int I=0;I<Groups.Num();++I){auto*G=Groups[I].Get();G->ClearInstances();G->SetStaticMesh(Mesh);if(Mat){G->SetMaterial(0,Mat);if(auto*M=G->CreateDynamicMaterialInstance(0))M->SetVectorParameterValue(TEXT("Tint"),Colors[I%3]);}}
  double Diameter=Mesh->GetBounds().BoxExtent.GetMax()*2;for(size_t Id=0;Id<P.size();++Id){const auto& A=P[Id];Groups[int(A.w)]->AddInstance(FTransform(FQuat::Identity,FVector(A.x,-A.y,A.z)*100,FVector((200.*LoadedRadiiM[Id])/Diameter)));}
  Stage=FString::Printf(TEXT("Initial charge: %d particles"),ParticleCount);if(HasActorBegunPlay()){powder::GranularConfig C;C.backend=static_cast<powder::GranularBackend>(ComputeBackend);C.cuda_ptx_file=TCHAR_TO_UTF8(*FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("SourceAssets/PowderCUDA/plant_sm89.ptx")));C.plant=true;C.plant_recover_particles=C.backend==powder::GranularBackend::OpenCL;C.plant_threaded=true;C.kernel_optimize=true;C.plant_data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));RotorPivotCm=FVector(C.plant_data[1].x,-C.plant_data[1].y,C.plant_data[1].z)*100;C.plant_wall_mode=(C.plant_data[10].x==2&&C.plant_data[13].z>0&&C.plant_data[13].w>0)?(P.size()>=3000?5u:3u):0u;if(int(C.plant_data[11].x)!=SectionTest)throw std::runtime_error("section mode/data mismatch");if(C.backend!=powder::GranularBackend::OpenCL&&C.plant_wall_mode==3)C.plant_wall_mode=5;C.plant_powered_mixer=PoweredMixer;C.mixer_drive.input_w=MixerInputPowerW;C.mixer_drive.torque_nm=MixerMaxTorqueNm;C.mixer_drive.inertia_kg_m2=MixerInertiaKgM2;C.mixer_drive.efficiency=MixerDriveEfficiency;C.mixer_drive.supply_fraction=MixerPowerFraction;C.mixer_drive.ramp_seconds=MixerRampSeconds;C.mixer_drive.brake_nm=MixerBrakeTorqueNm;C.mixer_drive.trip_seconds=MixerTripSeconds;C.plant_powered_valves=PoweredValves&&C.backend==powder::GranularBackend::OpenCL;C.small_valve.torque_nm=SmallValveTorqueNm;C.small_valve.holding_nm=SmallValveTorqueNm;C.large_valve.torque_nm=LargeValveTorqueNm;C.large_valve.holding_nm=LargeValveTorqueNm;C.small_valve.electrical_w=SmallValveElectricalW;C.large_valve.electrical_w=LargeValveElectricalW;C.small_valve.travel_seconds=SmallValveTravelSeconds;C.large_valve.travel_seconds=LargeValveTravelSeconds;C.small_valve.supply_fraction=C.large_valve.supply_fraction=ValvePowerFraction;
  ConfigureFixedMixerObstacles(GetWorld(),C);
  C.dedicated_supply_drive=true; C.supply_drive=C.small_valve;
  C.supply_drive.electrical_w*=2; C.supply_drive.travel_seconds*=.5f;
  C.wh_inlet_valve=C.supply_drive;
  C.wh_inlet_valve.torque_nm=C.wh_inlet_valve.holding_nm=WHInletTorqueNm;
  ValvePivotsCm.Empty();ValveAxesUE.Empty();
  for(int I=0;I<int(C.plant_data[5].y);++I){
   const int K=int(C.plant_data[5].x)+2*I;const auto G=C.plant_data[K],Target=C.plant_data[K+1];
   ValvePivotsCm.Add(FVector(G.x,-G.y,G.z)*100);
   const double Yaw=Target.x==3?double(Target.w):0.;
   ValveAxesUE.Add(Target.x==4?FVector::UpVector:FVector(FMath::Cos(Yaw),-FMath::Sin(Yaw),0));
  }
  C.radius=ParticleRadiusM;C.plant_supplier_radii=SupplierRadii;
  if(!LoadedRadiiM.IsEmpty() && LoadedRadiiM.ContainsByPredicate([this](float R){return R!=ParticleRadiusM;})){
   if(C.backend!=powder::GranularBackend::OpenCL)throw std::runtime_error("different hopper diameters require OpenCL");
   C.plant_particle_radii.assign(LoadedRadiiM.begin(),LoadedRadiiM.end());
  }
  C.count=unsigned(P.size());C.dt=P.empty()?.001f:float(FixedDt);C.iterations=unsigned(ContactIterations);
  if((!P.empty()||LoadedForeignCharge!=EPlantForeignCharge::None) && SimulationMode==EPlantSimulationMode::Simplified){
   C.simplified_plant=true;
   C.plant_local_step_level=unsigned(FMath::Clamp(LocalStepLevel.GetValueOnGameThread(),0,2));
   C.plant_sparse_valves=SparseValveLoads.GetValueOnGameThread()!=0;
   C.dt=FMath::Min(float(FixedDt)*50.f,.0005f);
   C.iterations=FMath::Clamp(unsigned(ContactIterations)/4,2u,4u);
  }
  auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));for(auto V:Rotor)if(V.Actor)V.Actor->SetActorTransform(V.Initial);ControlTargets.Running=Running;ControlTargets.RPM=MixerRPM;ControlTargets.Pressure=TestPressureDropPa;Runtime=new FPlantRuntime(std::move(C),std::move(P),std::move(Routes),StageTimeoutSeconds,MinimumReceiverFraction,ReceiverTransferSeconds,Running,TestPressureDropPa,0,TransferSettings,MixerBoundsMinM,MixerBoundsMaxM,RegulatedPressureEnabled,ProcessPlantBinding::IsLowPoly(GetPathName())&&SectionTest==0,MoveTemp(SupplierById),LoadedForeignCharge);PublishControls();ApplySimulationFrameRate();}
 }catch(const std::exception&E){Error=UTF8_TO_TCHAR(E.what());Running=false;}}
void APowderPlantTest::BeginPlay(){if(DemoRealtime){BeginDemoPlay();return;}Super::BeginPlay();
#if WITH_EDITOR
 // A PIE fixture applies only to the duplicated level actor, before its first GPU initialization.
 if(GetWorld()->WorldType==EWorldType::PIE&&ProcessPlantBinding::IsLowPoly(GetPathName())){
  FString Fixture;
  if(FParse::Value(FCommandLine::Get(),TEXT("PlantPIEChargeDir="),Fixture)&&!Fixture.IsEmpty())DataDirectory=Fixture;
 }
#endif
 TArray<int32> SavedParticleCounts;EPlantSimulationMode SavedMode;if(UProcessControlService::LoadParticleSettings(DataDirectory,SavedParticleCounts,SavedMode,&NextChargeDiameterMm)){OverrideParticleCounts=true;InitialParticleCountsOverride=MoveTemp(SavedParticleCounts);SimulationMode=SavedMode;ComputeBackend=EPlantComputeBackend::OpenCL;}if(GEngine)GEngine->RemoveOnScreenDebugMessage(3101);if(auto*FPS=IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))){PreviousMaxFPS=FPS->GetFloat();}FParse::Value(FCommandLine::Get(),TEXT("PlantSmokeSeconds="),SmokeSeconds);FParse::Value(FCommandLine::Get(),TEXT("PlantWallLimit="),SmokeWallLimit);SmokeStart=FPlatformTime::Seconds();CacheRotor();ValveVisuals.Empty();for(TActorIterator<AActor>It(GetWorld());It;++It){if(auto*C=Cast<APlantVisibilityController>(*It))Display=C;const FString N=It->GetActorNameOrLabel();if((N.StartsWith(TEXT("V101"))&&N.EndsWith(TEXT("_Disc")))||N==TEXT("ASSUMED_VT_MovingGate")||N==TEXT("BV272_210_Disc")||N==TEXT("BV272_212_Disc_hub")||N==TEXT("BV122_210_Disc")||N==TEXT("BV122_212_Disc_hub")||(N.Len()==10&&N.StartsWith(TEXT("V102"))&&N.EndsWith(TEXT("_Disc"))&&N[4]>='A'&&N[4]<='F')){ValveVisuals.Add(*It);if(auto* Mesh=It->GetComponentByClass<UStaticMeshComponent>())Mesh->SetMobility(EComponentMobility::Movable);}}ResetSimulation();}
void APowderPlantTest::Show(){
 if(DemoRealtime){ShowDemo();return;}
 if(!Runtime)return;
 TArray<FVector> SpherePositions;
 TArray<FPlantValveActuatorSnapshot> Actuators;
 uint32 OpenMask;
 bool DisplayHopperOpen,DisplayReceiverOpen;
 double RotorAngle;
 {
  std::lock_guard<std::mutex> Lock(Runtime->Mutex);
  if(!Runtime->Error.empty()){Error=UTF8_TO_TCHAR(Runtime->Error.c_str());Running=false;}
  if(Generation==Runtime->Generation)return;
  Generation=Runtime->Generation;
  const auto& Published=Runtime->Published;
  ComputeDevice=Published.GPUDevice;
  AppliedGaugePa=Published.AppliedGaugePressurePa;
  PressureApplied=Published.AppliedPressureValid;
  WeighingRegulatorM3s=Published.WeighingRegulatorM3s;
  TransferFlowM3s=Published.Transfer.CalculatedCarrierFlowM3s;
  PhysicalSeconds=Runtime->Time;
  ActualRate=Runtime->Wall>0?PhysicalSeconds/Runtime->Wall:0;
  InWeighingHopper=Runtime->WH; InReceiver=Runtime->RH; InMixer=Runtime->MX;
  CurrentPhase=Runtime->Phase;
  AppliedSupplierMask=Published.AppliedSupplierMask;
  AppliedHopperOpen=Published.AppliedHopperOpen;
  AppliedReceiverOpen=Published.AppliedReceiverOpen;
  Actuators=Published.ValveActuators;
  OpenMask=Runtime->OpenSuppliers; DisplayHopperOpen=Runtime->HopperOpen; DisplayReceiverOpen=Runtime->ReceiverOpen;
  RotorAngle=Runtime->Angle;
  Runtime->DisplayPoints=Runtime->Points;SpherePositions=Runtime->ForeignCentres;
 }
 for(int i=0;i<SpherePositions.Num() && ForeignMeshes.IsValidIndex(i);++i){
  ForeignMeshes[i]->SetWorldLocation(SpherePositions[i]);ForeignMeshes[i]->SetVisibility(true);
 }
 Stage=CurrentPhase==0?TEXT("공급기 → 칭량 호퍼"):CurrentPhase==1?TEXT("공급기 → 칭량 → 수취부 (연결 유동)"):TEXT("수신기 → 혼합기");
 auto& Transforms=Runtime->DisplayTransforms;
 Transforms.SetNum(Groups.Num());
 TArray<double,TInlineAllocator<8>> Scales;
 for(int32 Index=0; Index<Groups.Num(); ++Index){
  Transforms[Index].Reset();
  auto* Group=Groups[Index].Get();
  const double Diameter=Group && Group->GetStaticMesh()?2.*Group->GetStaticMesh()->GetBounds().BoxExtent.GetMax():0.;
  Scales.Add(Diameter>0.?200./Diameter:0.);
 }
 for(size_t Id=0;Id<Runtime->DisplayPoints.size();++Id){
  const auto& Point=Runtime->DisplayPoints[Id];
  const int32 Index=int32(Point.w);
  if(Scales.IsValidIndex(Index) && Scales[Index]>0.)
   Transforms[Index].Emplace(FQuat::Identity,FVector(Point.x,-Point.y,Point.z)*100.,FVector(Scales[Index]*LoadedRadiiM[Id]));
 }
 for(int32 Index=0; Index<Groups.Num(); ++Index){
  if(!Transforms[Index].IsEmpty())Groups[Index]->BatchUpdateInstancesTransforms(0,Transforms[Index],false,true,true);
 }
 for(auto V:ValveVisuals)if(V){const FString N=V->GetActorNameOrLabel();int I=N.StartsWith(TEXT("V101"))?int(N[4]-TCHAR('A')):N.StartsWith(TEXT("ASSUMED"))?SupplierOpen.Num():N.StartsWith(TEXT("BV272"))?SupplierOpen.Num()+1:INDEX_NONE;
  const bool ReceiverInlet=N.StartsWith(TEXT("BV122"));
  if(ReceiverInlet){
   // The imported BV122 disc is already aligned with the pipe at 90 degrees.
   V->SetActorHiddenInGame(Display&&Display->ViewMode==EPlantViewMode::Hidden);
   continue;
  }
  const bool Inlet=N.StartsWith(TEXT("V102"));
  if(Inlet){
   I=SupplierOpen.Num()+2+int(N[4]-TCHAR('A'));
   if(!ValvePivotsCm.IsValidIndex(I))continue; // Fixed-open source model.
  }
  if(Actuators.IsValidIndex(I)&&ValvePivotsCm.IsValidIndex(I)&&ValveAxesUE.IsValidIndex(I)){auto& Initial=ValveInitialTransforms.FindOrAdd(V,V->GetActorTransform());const auto& A=Actuators[I];FQuat Q(ValveAxesUE[I],-FMath::DegreesToRadians(A.AngleDegrees-(Inlet?90.:0.)));FTransform ValveTransform=Initial;ValveTransform.SetLocation(ValvePivotsCm[I]+Q.RotateVector(Initial.GetLocation()-ValvePivotsCm[I]));ValveTransform.SetRotation(Q*Initial.GetRotation());V->SetActorTransform(ValveTransform);V->SetActorHiddenInGame(Display&&Display->ViewMode==EPlantViewMode::Hidden);}
  else {const bool LegacyOpen=(N.StartsWith(TEXT("V101"))&&I>=0&&(OpenMask&(1u<<I)))||(N.StartsWith(TEXT("ASSUMED"))&&DisplayHopperOpen)||(N.StartsWith(TEXT("BV272"))&&DisplayReceiverOpen);V->SetActorHiddenInGame(LegacyOpen||(Display&&Display->ViewMode==EPlantViewMode::Hidden));}
 }
 FQuat Q(FVector(1,0,0),-RotorAngle);const FVector Pivot=RotorPivotCm;for(auto V:Rotor)if(V.Actor){FTransform X=V.Initial;X.SetLocation(Pivot+Q.RotateVector(V.Initial.GetLocation()-Pivot));X.SetRotation(Q*V.Initial.GetRotation());V.Actor->SetActorTransform(X);}}
void APowderPlantTest::Tick(float D){if(DemoRealtime){TickDemoRuntime(D);return;}Super::Tick(D);
 // Finish a service-requested stop even if that UI owner has detached. Never pause before actual closure.
 if(AutomaticCancelStopPending&&Runtime){
  const auto S=GetSimulationSnapshot();
  if(S.Validity==EPlantValueValidity::Valid&&S.ProcessedControlRevision>=ControlTargets.Revision&&
     (!S.InletCount||S.ValveActuators.Num()==S.ExpectedValveCount())&&
     !ControlTargets.ProcessInletTargets&&!S.RequestedInlets&&!ControlTargets.Suppliers&&!ControlTargets.WeighingOpen&&!ControlTargets.ReceiverOpen&&!ControlTargets.MixerEnabled&&
     S.AppliedSupplierMask==0&&!S.AppliedHopperOpen&&!S.AppliedReceiverOpen&&S.AppliedRPMValid&&S.AppliedRPM==0&&
     S.AppliedPressureValid&&S.SuppliersVented()&&S.AppliedGaugePressurePa.IsZero()&&ControlTargets.GaugePressurePa.IsZero()&&
     !S.ValveActuators.ContainsByPredicate([](const auto& V){return V.Tripped||!V.Closed;})&&
     !AnyPlantPurge(S,[](const auto& P){return P.Supported&&(!P.Valid||P.RequestedEnabled||P.AppliedEnabled||P.RequestedGaugePa!=0||P.AppliedGaugePa!=0||P.FlowM3s!=0);})){
   AutomaticCancelStopPending=false;Running=ControlTargets.Running=false;++ControlTargets.Revision;PublishControls();
  }
 }
if(auto*PC=GetWorld()->GetFirstPlayerController()){const auto* UI=GetWorld()->GetSubsystem<UProcessUIStateSubsystem>();if(LegacyControlsAllowed()&&(!UI||!UI->IsReadOnlyScreenActive())){if(PC->WasInputKeyJustPressed(EKeys::SpaceBar))Running=!Running;if(PC->WasInputKeyJustPressed(EKeys::R))ResetSimulation();if(PC->WasInputKeyJustPressed(EKeys::O))ExportSnapshot();}if(auto*Camera=Cast<ACameraActor>(PC->GetViewTarget())){int View=-1;if(PC->WasInputKeyJustPressed(EKeys::One))View=0;if(PC->WasInputKeyJustPressed(EKeys::Two))View=1;if(PC->WasInputKeyJustPressed(EKeys::Three))View=2;if(PC->WasInputKeyJustPressed(EKeys::Four))View=3;if(View>=0){FVector Targets[]{FVector(0,-140,260),FVector(0,0,115),FVector(300,0,275),FVector(300,0,90)};FVector Target=Targets[View];Camera->SetActorLocation(Target+FVector(80,View==0?300:150,60));Camera->SetActorRotation((Target-Camera->GetActorLocation()).Rotation());}}}if(Runtime){if(ControlOwner.IsValid()){Running=ControlTargets.Running;MixerRPM=ControlTargets.RPM;MixerEnabled=ControlTargets.MixerEnabled;WeighingHopperOpen=ControlTargets.WeighingOpen;ReceiverOpen=ControlTargets.ReceiverOpen;for(int i=0;i<SupplierOpen.Num();++i)SupplierOpen[i]=(ControlTargets.Suppliers&(uint32(1)<<i))!=0;}else{if(ControlTargets.WeighingOpenRevision)RevokePreparedOpening();if(ControlTargets.SupplyAPurgeRevision||ControlTargets.SupplyAPurgeEnabled||ControlTargets.SupplyAPurgeGaugePa!=0)RevokeSupplyAPurge();ControlTargets.Running=Running;ControlTargets.Pressure=TestPressureDropPa;ControlTargets.RPM=MixerRPM;ControlTargets.MixerEnabled=MixerEnabled;ControlTargets.Suppliers=0;for(int i=0;i<SupplierOpen.Num();++i)if(SupplierOpen[i])ControlTargets.Suppliers|=uint32(1)<<i;ControlTargets.WeighingOpen=WeighingHopperOpen;ControlTargets.ReceiverOpen=ReceiverOpen;}PublishControls();}LastShow+=D;if(ParticleCount==0||LastShow>.1){Show();LastShow=0;}if(SmokeSeconds>0){if(!SmokeShot&&PhysicalSeconds>=SmokeSeconds*.4){if(auto*PC=GetWorld()->GetFirstPlayerController())if(auto*Camera=Cast<ACameraActor>(PC->GetViewTarget())){FVector Target(0,-140,260);Camera->SetActorLocation(Target+FVector(30,300,60));Camera->SetActorRotation((Target-Camera->GetActorLocation()).Rotation());}FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("PlantFlowPreview.png"),true,false);SmokeShot=true;}
 if(PhysicalSeconds>=SmokeSeconds||!Error.IsEmpty()||FPlatformTime::Seconds()-SmokeStart>SmokeWallLimit){ExportSnapshot();FString Report=FString::Printf(TEXT("{\"count\":%d,\"physical_s\":%.9g,\"actual_rate\":%.9g,\"wh\":%d,\"rh\":%d,\"mixer\":%d,\"failed\":%s}"),ParticleCount,PhysicalSeconds,ActualRate,InWeighingHopper,InReceiver,InMixer,Error.IsEmpty()&&PhysicalSeconds>=SmokeSeconds?TEXT("false"):TEXT("true"));FFileHelper::SaveStringToFile(Report,*(FPaths::ProjectSavedDir()/TEXT("PlantSmoke.json")));if(!Error.IsEmpty())FFileHelper::SaveStringToFile(Error,*(FPaths::ProjectSavedDir()/TEXT("PlantSmokeError.txt")));FPlatformMisc::RequestExitWithStatus(false,Error.IsEmpty()&&PhysicalSeconds>=SmokeSeconds?0:1);SmokeSeconds=0;}}}
void APowderPlantTest::ExportSnapshot(){if(DemoRealtime){ExportSnapshotToFile(FPaths::ProjectSavedDir()/TEXT("PlantSnapshot.csv"));return;}if(!Runtime)return;std::lock_guard<std::mutex>L(Runtime->Mutex);std::ostringstream S;S<<"id,species,x_m,y_m,z_m\n";unsigned Id=0;for(auto A:Runtime->Points)S<<Id++<<','<<A.w<<','<<A.x<<','<<A.y<<','<<A.z<<'\n';FFileHelper::SaveStringToFile(UTF8_TO_TCHAR(S.str().c_str()),*(FPaths::ProjectSavedDir()/TEXT("PlantSnapshot.csv")));}
void APowderPlantTest::EndPlay(const EEndPlayReason::Type Reason){Stop();if(auto*FPS=IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))if(AppliedMaxFPS>0&&FPS->GetFloat()==AppliedMaxFPS)FPS->Set(PreviousMaxFPS,ECVF_SetByCode);Super::EndPlay(Reason);}

void APowderPlantTest::InitializeSuppliers(){
 FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/DataDirectory);
 auto Data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
 SupplierOpen.Init(false,int32(powder::plant_supplier_gates(Data).size()));
}
void APowderPlantTest::ToggleSupplier(int32 Index){
 if(DemoRealtime)DemoAutoCycle=false;if(LegacyControlsAllowed()&&HasActorBegunPlay()&&CurrentPhase<2&&Error.IsEmpty()&&SupplierOpen.IsValidIndex(Index))SupplierOpen[Index]=!SupplierOpen[Index];
}
void APowderPlantTest::ToggleWeighingHopper(){
 if(DemoRealtime)DemoAutoCycle=false;if(LegacyControlsAllowed()&&HasActorBegunPlay()&&CurrentPhase<2&&Error.IsEmpty())WeighingHopperOpen=!WeighingHopperOpen;
}
void APowderPlantTest::ToggleReceiver(){if(DemoRealtime)DemoAutoCycle=false;if(LegacyControlsAllowed()&&HasActorBegunPlay()&&Error.IsEmpty())ReceiverOpen=!ReceiverOpen;}
void APowderPlantTest::ToggleMixer(){if(DemoRealtime)DemoAutoCycle=false;if(LegacyControlsAllowed()&&HasActorBegunPlay()&&Error.IsEmpty())MixerEnabled=!MixerEnabled;}
TSharedRef<SWidget> APowderPlantTest::BuildSimulationPanel(){if(DemoRealtime){return BuildDemoPanel();}
 if(SupplierOpen.IsEmpty()){try{InitializeSuppliers();}catch(const std::exception&E){Error=UTF8_TO_TCHAR(E.what());}}
 const TWeakObjectPtr<APowderPlantTest> Weak(this);
 TSharedRef<SVerticalBox> Panel=SNew(SVerticalBox);
 if(SectionTest>0){const TCHAR*Names[]{TEXT(""),TEXT("공급기 → 칭량호퍼 | 칭량부 시험 흡입압"),TEXT("칭량호퍼 → 수취부 | 칭량부 대기압·수취부 시험 흡입압"),TEXT("수취부 → 혼합기 | 양쪽 대기압·중력 배출"),TEXT("혼합기 내부 | 공기 이송 없음")};Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(Names[FMath::Clamp(SectionTest,0,4)]))];}
 if(DataDirectory.Contains(TEXT("ProcessPlantHybrid")))Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(TEXT("혼합 충돌 시험: 관·연결부 메시 / 호퍼·혼합기 OBB")))];
 if(DataDirectory.Contains(TEXT("ProcessPlantOBB")))Panel->AddSlot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(TEXT("OBB 통로 근사 시험 · 원본 형상과 다름")))];
 Panel->AddSlot().AutoHeight().Padding(0,0,0,6)[SNew(STextBlock).Text_Lambda([Weak](){
  if(!Weak.IsValid())return FText::GetEmpty();
  return FText::FromString(Weak->SimulationMode==EPlantSimulationMode::Simplified && Weak->ParticleCount>0
   ? TEXT("간이 시뮬레이션 · GPU 공유") : TEXT("시뮬레이션 정보"));
 })];
 Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text_Lambda([Weak](){
  if(!Weak.IsValid())return FText::GetEmpty();const auto*P=Weak.Get();
  return FText::FromString(FString::Printf(TEXT("시간 %.3f초 | 실제 속도 %.4f배\n입자 %d개 | %s\n칭량 %d · 수신기 %d · 혼합기 %d\n통로/기타 %d | %s"),P->PhysicalSeconds,P->ActualRate,P->ParticleCount,*(P->SectionTest>0?FString::Printf(TEXT("구간 %d 독립 시험"),P->SectionTest):P->Stage),P->InWeighingHopper,P->InReceiver,P->InMixer,P->ParticleCount-P->InWeighingHopper-P->InReceiver-P->InMixer,P->Running?TEXT("계산 중"):TEXT("일시정지")));
 })];
 if(SectionTest==0||SectionTest==1)Panel->AddSlot().AutoHeight().Padding(0,8,0,4)[SNew(STextBlock).Text(FText::FromString(TEXT("공급기 밸브 · 시작/초기화 시 모두 닫힘")))];
 for(int32 I=0;I<SupplierOpen.Num()&&(SectionTest==0||SectionTest==1);++I){
  Panel->AddSlot().AutoHeight().Padding(0,2)[SNew(SHorizontalBox)
   + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak,I](){
    if(!Weak.IsValid()||!Weak->SupplierOpen.IsValidIndex(I))return FText::GetEmpty();
    bool Want=Weak->SupplierOpen[I],Open=(Weak->AppliedSupplierMask&(uint32(1)<<I))!=0;
    const TCHAR*State=Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기 (입자 통과 중)"):TEXT("닫힘"));
    return FText::FromString(FString::Printf(TEXT("공급기 %c · %s"),TCHAR('A'+I),State));
   })]
   + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
    .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->LegacyControlsAllowed()&&Weak->HasActorBegunPlay()&&Weak->CurrentPhase<2&&Weak->Error.IsEmpty();})
    .OnClicked_Lambda([Weak,I](){if(Weak.IsValid())Weak->ToggleSupplier(I);return FReply::Handled();})
    [SNew(STextBlock).Text_Lambda([Weak,I](){return FText::FromString(Weak.IsValid()&&Weak->SupplierOpen.IsValidIndex(I)&&Weak->SupplierOpen[I]?TEXT("닫기"):TEXT("열기"));})]]];
 }
 if(SectionTest==0||SectionTest==2)Panel->AddSlot().AutoHeight().Padding(0,8,0,0)[SNew(SHorizontalBox)
  + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak](){
   if(!Weak.IsValid())return FText::GetEmpty();bool Want=Weak->WeighingHopperOpen,Open=Weak->AppliedHopperOpen;
   const TCHAR*State=Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기 (입자 통과 중)"):TEXT("닫힘"));
   return FText::FromString(FString::Printf(TEXT("공용 칭량 호퍼 · %s"),State));
  })]
  + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
   .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->LegacyControlsAllowed()&&Weak->HasActorBegunPlay()&&Weak->CurrentPhase<2&&Weak->Error.IsEmpty();})
   .OnClicked_Lambda([Weak](){if(Weak.IsValid())Weak->ToggleWeighingHopper();return FReply::Handled();})
   [SNew(STextBlock).Text_Lambda([Weak](){return FText::FromString(Weak.IsValid()&&Weak->WeighingHopperOpen?TEXT("닫기"):TEXT("열기"));})]]];
 for(int Control=0;Control<2;++Control){
  if(SectionTest!=0&&!(Control==0?SectionTest==3:(SectionTest==3||SectionTest==4)))continue;
  Panel->AddSlot().AutoHeight().Padding(0,6,0,0)[SNew(SHorizontalBox)
   + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak,Control](){
    if(!Weak.IsValid())return FText::GetEmpty();
    if(Control==1)return FText::FromString(FString::Printf(TEXT("혼합기 · %s (%.1f RPM)"),Weak->MixerEnabled?TEXT("가동 요청"):TEXT("정지"),Weak->MixerRPM));
    bool Want=Weak->ReceiverOpen,Open=Weak->AppliedReceiverOpen;
    return FText::FromString(FString::Printf(TEXT("수취부 → 혼합기 · %s"),Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기"):TEXT("닫힘"))));
   })]
   + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
    .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->LegacyControlsAllowed()&&Weak->HasActorBegunPlay()&&Weak->Error.IsEmpty();})
    .OnClicked_Lambda([Weak,Control](){if(Weak.IsValid()){if(Control)Weak->ToggleMixer();else Weak->ToggleReceiver();}return FReply::Handled();})
    [SNew(STextBlock).Text_Lambda([Weak,Control](){return FText::FromString(Control?(Weak.IsValid()&&Weak->MixerEnabled?TEXT("정지"):TEXT("시작")):(Weak.IsValid()&&Weak->ReceiverOpen?TEXT("닫기"):TEXT("열기")));})]]];
 }
 Panel->AddSlot().AutoHeight().Padding(0,8,0,0)[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(TEXT("1~4: 장치 확대 | Space: 일시정지\nR: 초기화 | O: 입자 저장\n관로 압력 근사 + GPU 입자 시험 · 미보정")))];
 Panel->AddSlot().AutoHeight().Padding(0,4)[SNew(STextBlock).WrapTextAt(350).ColorAndOpacity(FLinearColor(1,.25,.2)).Text_Lambda([Weak](){return Weak.IsValid()?FText::FromString(Weak->Error):FText::GetEmpty();})];
 return SNew(SBox).WidthOverride(360)[Panel];
}

FPlantSimulationSnapshot APowderPlantTest::GetSimulationSnapshot() const {
 check(IsInGameThread());
 FPlantSimulationSnapshot Result;
 if(Runtime){std::lock_guard<std::mutex> Lock(Runtime->Mutex);Result=Runtime->Published;}
 else {Result.Validity=EPlantValueValidity::Initializing;Result.Execution=EPlantExecutionState::Initializing;}
 if(Result.Transfer.Connection!=ControlTargets.ObservationConnection){
  Result.WeighingLoadCell.Validity=Result.WeighingMass.Validity=Result.PipeMass.Validity=Result.ReceiverMass.Validity=EPlantValueValidity::Unknown;
  Result.Transfer=FPlantTransferSnapshot();Result.Transfer.Connection=ControlTargets.ObservationConnection;
  Result.Transfer.State=EPlantTransferState::Indeterminate;Result.Transfer.Reason=TEXT("연결 변경으로 이전 이송 결과를 무효화했습니다. 새 확인값을 기다리세요.");
  Result.DoseCutoff.Valid=false;Result.DoseCutoff.Armed=false;Result.DoseCutoff.Cancelled=true;
  Result.FeedPreparation=FPlantFeedPreparationSnapshot();Result.SupplyAPurge.Valid=false;Result.SupplyBPurge.Valid=false;Result.SupplyCPurge.Valid=false;Result.SupplyDPurge.Valid=Result.SupplyEPurge.Valid=Result.SupplyFPurge.Valid=false;Result.SupplyABatch.Valid=false;Result.MixerFeed.Valid=false;
 }
 Result.Epoch=SnapshotEpoch;Result.SourceActorPath=GetPathName();Result.RequestedControlRevision=ControlTargets.Revision;
 Result.EquipmentOnly=ParticleCount==0;Result.TotalParticleCount=ParticleCount;Result.InitialSupplierCounts=InitialSupplierCounts;Result.RequestedSuppliers=SupplierOpen;Result.RequestedInlets=ControlTargets.ProcessInletTargets;
 if(Result.InletCloseRequested&&ControlTargets.InletDose.Capture>0&&Result.InletDoseCapture==ControlTargets.InletDose.Capture&&
    Result.InletDoseSupplier==ControlTargets.InletDose.Supplier)
  Result.RequestedInlets&=~(1u<<Result.InletDoseSupplier);
 Result.RequestedHopperOpen=WeighingHopperOpen;Result.RequestedReceiverOpen=ReceiverOpen;
 Result.RequestedReceiverDischargeAir=ControlTargets.ReceiverAirRequested;
 Result.AwaitingOperationStart=AwaitingOperationStart;
 Result.RequestedRunning=Running;Result.RequestedMixerEnabled=MixerEnabled;Result.RequestedRPM=ControlTargets.SpeedRevision>0?ControlTargets.SpeedRPM:MixerRPM;
 Result.RequestedSupplierPa=ControlTargets.SupplierPa;Result.RequestedGaugePressurePa=ControlTargets.GaugePressurePa;
 for(int I=0;I<6;++I){auto& Purge=PlantPurgeFor(Result,I);Purge.RequestedEnabled=ControlTargets.SupplyPurgeSupplier==I&&ControlTargets.SupplyAPurgeEnabled;Purge.RequestedGaugePa=ControlTargets.SupplyPurgeSupplier==I?ControlTargets.SupplyAPurgeGaugePa:0;}
 if(!Error.IsEmpty()){Result.Error=Error;Result.Validity=EPlantValueValidity::Error;Result.Execution=EPlantExecutionState::Fault;}
 if(Result.Validity!=EPlantValueValidity::Valid){Result.WeighingLoadCell.Validity=Result.WeighingMass.Validity=Result.PipeMass.Validity=Result.ReceiverMass.Validity=Result.Validity;Result.Transfer.Validity=Result.Validity;Result.SupplyAPurge.Valid=false;Result.SupplyBPurge.Valid=false;Result.SupplyCPurge.Valid=false;Result.SupplyDPurge.Valid=Result.SupplyEPurge.Valid=Result.SupplyFPurge.Valid=false;Result.SupplyABatch.Valid=false;Result.MixerFeed.Valid=false;}
 if(Result.Validity==EPlantValueValidity::Valid){
  if(!Running&&Result.Execution==EPlantExecutionState::Running)Result.Execution=EPlantExecutionState::PauseRequested;
  if(Running&&Result.Execution==EPlantExecutionState::Paused)Result.Execution=EPlantExecutionState::ResumeRequested;
 }
 return Result;
}


bool APowderPlantTest::LegacyControlsAllowed() const { return !ControlOwner.IsValid() && !AwaitingOperationStart; }

bool APowderPlantTest::ClaimControl(UProcessControlService* ServiceOwner)
{
 check(IsInGameThread());
 if(DemoRealtime)return false;
 if(ControlOwner.IsValid() && ControlOwner.Get()!=ServiceOwner)return false;
 if(!ControlOwner.IsValid()){
  ++ControlTargets.ObservationConnection;
  ControlTargets.Running=Running;ControlTargets.Pressure=TestPressureDropPa;ControlTargets.RPM=MixerRPM;
  ControlTargets.MixerEnabled=MixerEnabled;ControlTargets.WeighingOpen=WeighingHopperOpen;ControlTargets.ReceiverOpen=ReceiverOpen;
  ControlTargets.Suppliers=0;for(int32 I=0;I<SupplierOpen.Num();++I)if(SupplierOpen[I])ControlTargets.Suppliers|=uint32(1)<<I;
 }
 ControlOwner=ServiceOwner;PublishControls();return true;
}

void APowderPlantTest::ReleaseControl(UProcessControlService* ServiceOwner)
{
 check(IsInGameThread());
 if(ControlOwner.Get()!=ServiceOwner)return;
 ControlTargets.ReceiverAirRequested=false;
 RevokeTransferPressure();
 if(ControlTargets.MixRun)MixerEnabled=ControlTargets.MixerEnabled=false;
 ControlTargets.SpeedRevision=ControlTargets.MixRun=0;
 ControlTargets.RecoveryRevision=0;ControlTargets.AutomaticMixClock=false;
 RevokeDoseCutoff();RevokePreparedOpening();RevokeSupplyAPurge();
 if(ControlTargets.AutomaticAction==1)ReceiverOpen=ControlTargets.ReceiverOpen=false;
 if(ControlTargets.AutomaticAction==2)MixerEnabled=ControlTargets.MixerEnabled=false;
 ControlTargets.DoseFinalizeRevision=ControlTargets.DoseCaptureRevision=0;ControlTargets.DoseDeadline=0;ControlTargets.DoseFullStock=false;
 ControlTargets.BatchTransitionRevision=ControlTargets.BatchTransitionCapture=0;ControlTargets.AutomaticAction=0;ControlTargets.AutomaticActionRevision=ControlTargets.AutomaticBatchRevision=0;
 ControlTargets.ManualWeighingOpen=false;ControlTargets.InletDose={};ControlTargets.ProcessInletTargets=0;ControlOwner.Reset();++ControlTargets.ObservationConnection;PublishControls();
}

bool APowderPlantTest::ValidateControl(int64 Epoch,FString& Reason) const
{
 check(IsInGameThread());
 if(!ControlOwner.IsValid()){Reason=TEXT("제어 서비스가 연결되지 않았습니다.");return false;}
 if(Epoch!=SnapshotEpoch){Reason=TEXT("초기화 세대가 변경되었습니다.");return false;}
 const auto State=GetSimulationSnapshot();
 if(!Runtime||!HasActorBegunPlay()||State.Validity!=EPlantValueValidity::Valid||State.Execution==EPlantExecutionState::Fault){Reason=TEXT("작업자를 사용할 수 없습니다. 오류 시 복구·초기화가 필요합니다.");return false;}
 if(SectionTest!=0||!ProcessPlantBinding::SupportedCount(SupplierOpen.Num())){Reason=TEXT("이 제어 연결은 검증된 전체 공정 A~C 또는 A~F 구성만 지원합니다.");return false;}
 return true;
}

bool APowderPlantTest::AdmitExceptionStart(const FPlantExceptionSnapshot& Plan,FString& Reason,TFunctionRef<bool()> StartBatch)
{
 if(!ValidateControl(Plan.Epoch,Reason))return false;
 std::unique_lock<std::mutex> Lock(Runtime->Mutex);
 Runtime->ExceptionOffer=Plan;Runtime->OfferConnection=ControlTargets.ObservationConnection;
 const bool Replied=Runtime->OfferReply.wait_for(Lock,std::chrono::seconds(2),[&](){return Runtime->ReviewedOffer==Plan.BatchId||Runtime->Quit.load()||!Runtime->Error.empty();});
 if(!Replied||!Runtime->OfferAccepted||Runtime->Quit||!Runtime->Error.empty()||Runtime->OfferConnection!=ControlTargets.ObservationConnection){
  Runtime->ExceptionOffer={};
  Reason=Replied?TEXT("작업자가 이 모드의 예외 조건을 수락하지 않았습니다."):TEXT("예외 조건 작업자 접수 미확인 · 배치를 시작하지 않았습니다.");
  return false;
 }
 // StartBatch only locks the game-thread batch settings; it never sends worker commands.
 // Commit the batch and worker reservation together before either side can take its next step.
 if(!StartBatch()){Runtime->ExceptionOffer={};return false;}
 ControlTargets.ExceptionBatch=Plan.BatchId;ControlTargets.ExceptionBatchFinished=false;
 Runtime->ClearPreviousException=false;Runtime->LastCommittedOffer=Plan.BatchId;Runtime->CommittedRevision=ControlTargets.Revision;
 Runtime->Mailbox=ControlTargets;return true;
}
void APowderPlantTest::EndExceptionScope(bool Completed,bool NewNormalBatch)
{
 ControlTargets.ExceptionBatch.Invalidate();ControlTargets.ExceptionBatchFinished=Completed;
 if(!Runtime)return;
 std::lock_guard<std::mutex> Lock(Runtime->Mutex);
 if(NewNormalBatch){Runtime->LastCommittedOffer.Invalidate();Runtime->ClearPreviousException=true;}
 Runtime->Mailbox=ControlTargets;
}
void APowderPlantTest::PublishControls()
{
 if(!Runtime)return;
 std::lock_guard<std::mutex> Lock(Runtime->Mutex);
 Runtime->Mailbox=ControlTargets;
}

void APowderPlantTest::RevokeDoseCutoff()
{
 const int I=ControlTargets.DoseCutoffSupplier;
 if(ControlTargets.DoseCutoffRevision>0&&SupplierOpen.IsValidIndex(I)){
  SupplierOpen[I]=false;ControlTargets.Suppliers&=~(uint32(1)<<I);
 }
 ControlTargets.DoseCutoffRevision=0;ControlTargets.DoseCutoffBatch=0;ControlTargets.DoseCutoffRequestId.Invalidate();
}
bool APowderPlantTest::SetProcessInlet(int32 Index,bool Open,int64 Epoch,int64& Revision,FString& Reason,FPlantInletDoseTarget Meter)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(!GetSimulationSnapshot().HasInlet(Index)){Reason=TEXT("선택한 입구 구동기 위치 미확인");return false;}
 if(Open&&Index<6&&(Meter.Capture==0||Meter.Supplier==Index))ControlTargets.InletDose=Meter;
 const uint32 Bit=uint32(1)<<Index;
 if(Open)ControlTargets.ProcessInletTargets|=Bit;
 else ControlTargets.ProcessInletTargets&=~Bit;
 Revision=++ControlTargets.Revision;
 PublishControls();
 return true;
}
bool APowderPlantTest::SetSupplierValve(int32 Index,bool Open,int64 Epoch,int64& Revision,FString& Reason,double TargetKg,double ToleranceKg,int64 BatchRevision,FGuid RequestId,double Deadline)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(!Open)RevokeTransferPressure();
 if(!SupplierOpen.IsValidIndex(Index)){Reason=TEXT("지원하지 않는 공급기입니다.");return false;}
 if(Open&&(ControlTargets.SupplyAPurgeEnabled||AnyPlantPurge(GetSimulationSnapshot(),[](const auto& P){return P.AppliedEnabled;}))){Reason=TEXT("연결부 공기 정지 확인 후 공급 밸브를 여세요.");return false;}
 const bool Dose=Open&&BatchRevision>0;
 if(Dose){
  const auto S=GetSimulationSnapshot();
  if(S.InletCount&&(!S.HasInlet(Index)||!S.IsInletOpen(Index)||
      S.ValveActuators[S.RequestedSuppliers.Num()+2+Index].Tripped||!(ControlTargets.ProcessInletTargets&(1u<<Index)))){
   Reason=TEXT("선택한 WH-101 입구의 실제 열림 확인 필요");return false;
  }
 }
 if(Dose){
  const auto S=GetSimulationSnapshot();
  Reason=PlantDose::Validate(TargetKg,ToleranceKg,S.SourceKg(Index),S.SupplyABatch.InitialKg);
  if(!Reason.IsEmpty())return false;
  if(!S.DoseCutoff.Supported||Index>=6||!RequestId.IsValid()||!FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||
     S.SupplyABatch.CaptureRevision!=BatchRevision||S.SequentialBatch.ActiveSupplier!=Index||S.SupplyABatch.DoseFinalized||
     (S.SupplyABatch.SourceCount!=S.SupplyABatch.TotalCount&&!(ControlTargets.RecoveryRevision>0&&S.Recovery.Ticket==ControlTargets.RecoveryRevision&&S.Recovery.Valid&&S.Recovery.ForeignIds.IsEmpty()&&
      S.SupplyABatch.SourceCount+S.SupplyABatch.ConnectorCount+S.SupplyABatch.WeighingCount==S.SupplyABatch.TotalCount))||S.AppliedSupplierMask||ControlTargets.Suppliers||
     !ControlTargets.Running||!S.AppliedPressureValid||S.SupplierPressure(Index,true)!=S.SupplierPressure(Index,false)||S.AppliedGaugePressurePa!=ControlTargets.GaugePressurePa){
   Reason=TEXT("작업자 목표량 공급의 배치·재고·요청·실제 압력/밸브 조건 미확인");return false;
  }
 }
 RevokeDoseCutoff();
 SupplierOpen[Index]=Open;
 if(Open)ControlTargets.Suppliers|=uint32(1)<<Index;else ControlTargets.Suppliers&=~(uint32(1)<<Index);
 Revision=++ControlTargets.Revision;
 if(Dose){ControlTargets.DoseCutoffRequestId=RequestId;ControlTargets.DoseCutoffRevision=Revision;
  ControlTargets.DoseCutoffBatch=BatchRevision;ControlTargets.DoseCutoffEpoch=Epoch;ControlTargets.DoseCutoffSupplier=Index;
  ControlTargets.DoseCutoffTargetKg=TargetKg;ControlTargets.DoseCutoffToleranceKg=ToleranceKg;
  ControlTargets.DoseCutoffRequestedWall=FPlatformTime::Seconds();ControlTargets.DoseCutoffDeadline=Deadline;
 }
 PublishControls();return true;
}
bool APowderPlantTest::SetWeighingValve(bool Open,int64 Epoch,int64& Revision,FString& Reason,bool Manual,double PreparationDeadline,int64 RequiredBatchRevision)
{
 if(!ValidateControl(Epoch,Reason))return false;
 const auto S=GetSimulationSnapshot();

 if(Open&&RequiredBatchRevision>0&&S.InletCount==7&&!S.IsInletOpen(6)){
  Reason=TEXT("BV122 수취호퍼 입구의 실제 열림 확인 필요");return false;
 }
 if(Manual&&Open&&(ControlTargets.SupplyAPurgeEnabled||AnyPlantPurge(S,[](const auto& P){return P.AppliedEnabled;}))){
  Reason=TEXT("공급 연결부 공기 정지 확인 후 칭량 밸브를 여세요.");return false;
 }
 const bool Prepare=!Manual&&Open&&S.FeedPreparation.Enabled&&(!S.AppliedHopperOpen||S.ValveActuators.IsValidIndex(S.RequestedSuppliers.Num()));
 if(Prepare&&(!FMath::IsFinite(PreparationDeadline)||PreparationDeadline<=FPlatformTime::Seconds())){Reason=TEXT("공급 준비 요청의 유효한 제한 시간이 필요합니다.");return false;}
 if(Open)ControlTargets.ReceiverAirRequested=false;
 WeighingHopperOpen=ControlTargets.WeighingOpen=Open;Revision=++ControlTargets.Revision;
 ControlTargets.ManualWeighingOpen=Manual&&Open;
 ControlTargets.WeighingOpenRevision=Prepare?Revision:0;
 ControlTargets.RequiredABatchRevision=Prepare?RequiredBatchRevision:0;
 ControlTargets.WeighingOpenDeadline=Prepare?PreparationDeadline:0;
 ControlTargets.WeighingOpenLeaseUntil=Prepare?FPlatformTime::Seconds()+2.:0;
 PublishControls();return true;
}

void APowderPlantTest::MaintainPreparedOpening(int64 Revision,bool KeepAlive)
{
 if(ControlTargets.WeighingOpenRevision!=Revision||!Runtime)return;
 if(KeepAlive){ControlTargets.WeighingOpenLeaseUntil=FPlatformTime::Seconds()+2.;PublishControls();}
 else {WeighingHopperOpen=ControlTargets.WeighingOpen=false;ControlTargets.WeighingOpenRevision=0;ControlTargets.WeighingOpenLeaseUntil=0;++ControlTargets.Revision;PublishControls();}
}

void APowderPlantTest::RevokePreparedOpening()
{
 if(!ControlTargets.WeighingOpenRevision)return;
 if(GetSimulationSnapshot().FeedPreparation.State!=EPlantFeedPreparationState::Opened)
 {WeighingHopperOpen=ControlTargets.WeighingOpen=false;}
 ControlTargets.WeighingOpenRevision=0;ControlTargets.WeighingOpenLeaseUntil=0;++ControlTargets.Revision;
}
bool APowderPlantTest::SetReceiverDischargeAir(bool Enabled,int64 Epoch,int64& Revision,FString& Reason)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(Enabled){
  Reason=PlantControl::ReceiverAirStartReason(GetSimulationSnapshot());
  if(!Reason.IsEmpty())return false;
 }
 ControlTargets.ReceiverAirRequested=Enabled;
 Revision=++ControlTargets.Revision;PublishControls();return true;
}
bool APowderPlantTest::SetReceiverValve(bool Open,int64 Epoch,int64& Revision,FString& Reason,int64 RequiredBatchRevision,double Deadline)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(Open&&(ControlTargets.SupplyAPurgeEnabled||AnyPlantPurge(GetSimulationSnapshot(),[](const auto& P){return P.AppliedEnabled;}))){Reason=TEXT("연결부 공기 정지 확인 후 수취 출구를 여세요.");return false;}
 if(Open&&RequiredBatchRevision>0){const auto S=GetSimulationSnapshot();
  if(!FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||S.AppliedHopperOpen||S.RequestedHopperOpen||
     !S.SupplyABatch.Valid||S.SupplyABatch.CaptureRevision!=RequiredBatchRevision||
     (S.SupplyABatch.ReceiverCount!=S.SupplyABatch.TotalCount&&!(ControlTargets.RecoveryRevision>0&&S.Recovery.Ticket==ControlTargets.RecoveryRevision&&S.Recovery.ForeignIds.IsEmpty()&&
      S.SupplyABatch.ReceiverCount+S.SupplyABatch.MixerConnectorCount+S.SupplyABatch.MixerCount==S.SupplyABatch.TotalCount))||
     S.SupplyABatch.ForeignCount||S.SupplyABatch.UnknownCount||!S.SuppliersVented()||S.AppliedGaugePressurePa!=FVector::ZeroVector)
   {Reason=TEXT("수취 개방 전 이번 배치 전량·칭량 닫힘·압력0 확인 필요");return false;}}
 if(!Open||RequiredBatchRevision>0)ControlTargets.ReceiverAirRequested=Open;
 ReceiverOpen=ControlTargets.ReceiverOpen=Open;Revision=++ControlTargets.Revision;
 ControlTargets.AutomaticAction=Open&&RequiredBatchRevision>0?1:0;
 ControlTargets.AutomaticActionRevision=ControlTargets.AutomaticAction?Revision:0;
 ControlTargets.AutomaticBatchRevision=ControlTargets.AutomaticAction?RequiredBatchRevision:0;
 ControlTargets.AutomaticDeadline=Deadline;PublishControls();return true;
}
bool APowderPlantTest::SetMixerEnabled(bool Enabled,int64 Epoch,int64& Revision,FString& Reason,int64 RequiredBatchRevision,double Deadline)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(Enabled&&RequiredBatchRevision>0){const auto S=GetSimulationSnapshot();
  const auto& F=S.SequentialBatch.AdditiveActive&&S.SequentialBatch.AdditiveScheduled?S.InitialBatchMixerFeed:S.MixerFeed;
  if(!FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||S.AppliedReceiverOpen||S.RequestedReceiverOpen||
     F.State!=EPlantTransferState::Complete||F.CloseRevision<=F.OpeningRevision||
     S.SupplyABatch.CaptureRevision!=RequiredBatchRevision||ControlTargets.RPM<=0)
   {Reason=TEXT("수취 출구의 실제 닫힘·전량 투입·양수 목표 RPM 확인 전에는 혼합 시작 금지");return false;}}
 ControlTargets.AutomaticMixClock=Enabled&&RequiredBatchRevision>0;
 MixerEnabled=ControlTargets.MixerEnabled=Enabled;Revision=++ControlTargets.Revision;
 ControlTargets.SpeedRevision=0;ControlTargets.MixRun=ControlTargets.AutomaticMixClock?Revision:0;
 ControlTargets.AutomaticAction=Enabled&&RequiredBatchRevision>0?2:0;
 ControlTargets.AutomaticActionRevision=ControlTargets.AutomaticAction?Revision:0;
 ControlTargets.AutomaticBatchRevision=ControlTargets.AutomaticAction?RequiredBatchRevision:0;
 ControlTargets.AutomaticDeadline=Deadline;PublishControls();return true;
}
bool APowderPlantTest::SetLiveMixerRPM(double RPM,int64 Epoch,int64 MixRun,double EndSeconds,double Deadline,int64& Revision,FString& Reason)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(MixRun<=0||MixRun!=ControlTargets.MixRun||!ControlTargets.AutomaticMixClock||!ControlTargets.MixerEnabled||
    !ControlTargets.Running||!FMath::IsFinite(RPM)||RPM<=0||RPM>PlantControl::MaxRPM||float(RPM)==0.f||
    !FMath::IsFinite(EndSeconds)||!FMath::IsFinite(Deadline)){
  Reason=TEXT("현재 혼합 운전과 RPM 범위를 확인하세요.");return false;
 }
 ControlTargets.SpeedRPM=RPM;ControlTargets.SpeedDeadline=Deadline;ControlTargets.MixEndSeconds=EndSeconds;
 Revision=ControlTargets.SpeedRevision=++ControlTargets.SpeedSerial;PublishControls();return true;
}
bool APowderPlantTest::SetMixerRPM(double RPM,int64 Epoch,int64& Revision,FString& Reason)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(!FMath::IsFinite(RPM)||RPM<PlantControl::MinRPM||RPM>PlantControl::MaxRPM){Reason=TEXT("목표 회전속도는 유한한 0~30 rpm이어야 합니다.");return false;}
 MixerRPM=ControlTargets.RPM=RPM;Revision=++ControlTargets.Revision;PublishControls();return true;
}
bool APowderPlantTest::SetGaugePressure(int32 Target,double Pa,int64 Epoch,int64& Revision,FString& Reason,int64 TransferId,double Deadline,int32 Supplier,int64 Capture,int32 ActiveSource,bool AtFeedInlet)
{
 if(!ValidateControl(Epoch,Reason))return false;
 const auto S=GetSimulationSnapshot();
 if(!S.PressureControlEnabled||Target<0||Target>2){Reason=TEXT("이 해석 대상은 압력 설정을 지원하지 않습니다.");return false;}
 if(S.Execution!=EPlantExecutionState::Running||!Running){Reason=TEXT("계산 재개 후 새 압력 요청을 적용하세요. 일시정지 중에는 예약하지 않습니다.");return false;}
 if(Target==2&&Pa!=0&&(S.RequestedReceiverOpen||S.AppliedReceiverOpen)){Reason=TEXT("수취 출구 닫힘 확인 후 흡입 압력을 요청하세요.");return false;}
 if(Target==1&&ControlTargets.SupplyAPurgeEnabled&&Pa>=ControlTargets.SupplyAPurgeGaugePa){Reason=TEXT("연결부 공기 주입 압력은 칭량 압력보다 높아야 합니다. 공기 정지 후 변경하세요.");return false;}
 if(TransferId>0&&(Target==0||S.Transfer.Id!=TransferId||S.Transfer.State==EPlantTransferState::Complete||
    S.Transfer.State==EPlantTransferState::Indeterminate||!S.AppliedHopperOpen||!S.RequestedHopperOpen||S.AppliedReceiverOpen||S.RequestedReceiverOpen||
    !FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds())){Reason=TEXT("이송 종료·변경 또는 출구 상태 미확인 · 압력 조절 거부");return false;}
 if(Supplier!=INDEX_NONE&&(Target!=0||Supplier<0||Supplier>=6)){Reason=TEXT("공급원 압력 대상 오류");return false;}
 if(Capture>0&&(S.SupplyABatch.CaptureRevision!=Capture||S.SequentialBatch.ActiveSupplier!=ActiveSource)){
  Reason=TEXT("작업자 배치 또는 공급원이 변경되었습니다.");return false;
 }
 if(Capture>0){
  const bool SourceValid=ActiveSource>=0&&ActiveSource<6;
  const bool FeedTarget=SourceValid&&((Target==0&&Supplier==ActiveSource)||Target==1);
  const uint32 SourceBit=SourceValid?1u<<ActiveSource:0;
  const bool InletStroke=SourceValid&&S.HasInlet(ActiveSource)&&(ControlTargets.ProcessInletTargets&SourceBit)&&
     !ControlTargets.Suppliers&&!S.AppliedSupplierMask&&S.ValveActuators[ActiveSource].Closed&&
     !S.ValveActuators[S.RequestedSuppliers.Num()+2+ActiveSource].Closed;
  const bool SupplyStroke=SourceValid&&ControlTargets.Suppliers==SourceBit&&S.AppliedSupplierMask==int32(SourceBit)&&
     (!S.InletCount||S.IsInletOpen(ActiveSource));
  if(S.ValveActuators.ContainsByPredicate([](const auto& V){return V.Tripped;})){Reason=TEXT("밸브 과부하 · 압력 조절 취소");return false;}
  if(!SourceValid||(TransferId==0&&(!FeedTarget||!(AtFeedInlet?InletStroke:SupplyStroke)||
     S.RequestedHopperOpen||S.AppliedHopperOpen||S.RequestedReceiverOpen||S.AppliedReceiverOpen||
     (ControlTargets.DoseCutoffRevision>0&&(S.DoseCutoff.Cancelled||S.DoseCutoff.Triggered))))){
   Reason=TEXT("현재 공급원이 바뀌었거나 보호 닫힘이 시작되었습니다.");return false;
  }
 }
 auto Next=ControlTargets.GaugePressurePa;Next[Target]=Pa;
 try{powder::validate_plant_pressure_targets({Next.X,Next.Y,Next.Z});}
 catch(const std::exception&){Reason=TEXT("압력 거부: 각 공급호퍼·칭량 -1~+1, 수취 -1~0 kPa(g)의 유한한 값만 지원합니다.");return false;}
 if(Target==0){
  if(Supplier==INDEX_NONE)ControlTargets.SupplierPa.Reset();
  else{
   if(ControlTargets.SupplierPa.IsEmpty())ControlTargets.SupplierPa.Init(ControlTargets.GaugePressurePa.X,6);
   ControlTargets.SupplierPa[Supplier]=Pa;
  }
 }
 ControlTargets.PressureAtFeedInlet=AtFeedInlet;ControlTargets.PressureSource=ActiveSource;ControlTargets.PressureCapture=Capture;ControlTargets.PressureAxis=Target;
 if(Next.Z<0)ControlTargets.ReceiverAirRequested=false;
 ControlTargets.GaugePressurePa=Next;Revision=++ControlTargets.Revision;ControlTargets.GaugePressureRevision=Revision;
 ControlTargets.TransferPressureId=TransferId;ControlTargets.TransferPressureRevision=(TransferId>0||Capture>0)?Revision:0;ControlTargets.TransferPressureDeadline=Deadline;
 PublishControls();return true;
}
void APowderPlantTest::RevokeTransferPressure()
{
 if(ControlTargets.TransferPressureRevision<=0||!Runtime)return;
 // Linearize revocation with the worker field upload. Preserve a confirmed setting, retract an unprocessed target.
 std::lock_guard<std::mutex> Lock(Runtime->Mutex);
 const int32 Axis=ControlTargets.PressureAxis,Source=ControlTargets.PressureSource;
 const auto& Last=Runtime->Published;
 const bool Uploaded=Runtime->ScopedPressureUploadedRevision==ControlTargets.TransferPressureRevision;
 if(!Uploaded){
  RevokedPressureEpoch=SnapshotEpoch;
  RevokedPressureRevision=ControlTargets.TransferPressureRevision;
 }
 const double NominalSupply=Runtime->PublishedNominalSources.IsValidIndex(Source)?Runtime->PublishedNominalSources[Source]:Runtime->PublishedNominalCommon;
 const double Applied=Uploaded?Runtime->ScopedPressureUploadedPa:Axis==0?NominalSupply:Last.AppliedGaugePressurePa[Axis];
 ControlTargets.GaugePressurePa[Axis]=Applied;
 if(Axis==0&&ControlTargets.SupplierPa.IsValidIndex(Source))ControlTargets.SupplierPa[Source]=Applied;
 ControlTargets.PressureAtFeedInlet=false;ControlTargets.PressureCapture=0;ControlTargets.GaugePressureRevision=0;
 ControlTargets.TransferPressureId=ControlTargets.TransferPressureRevision=0;ControlTargets.TransferPressureDeadline=0;
 ++ControlTargets.Revision;Runtime->Mailbox=ControlTargets;
}
bool APowderPlantTest::SetSimulationRunning(bool Run,int64 Epoch,int64& Revision,FString& Reason,FPlantInletDoseTarget Meter)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(!Run&&ControlTargets.InletDose.Capture>0)
  ControlTargets.ProcessInletTargets&=~(1u<<ControlTargets.InletDose.Supplier);
 ControlTargets.InletDose=Run?Meter:FPlantInletDoseTarget();
 if(!Run){ControlTargets.ReceiverAirRequested=false;RevokeTransferPressure();if(ControlTargets.MixRun)MixerEnabled=ControlTargets.MixerEnabled=false;
 ControlTargets.SpeedRevision=ControlTargets.MixRun=0;
 ControlTargets.RecoveryRevision=0;ControlTargets.AutomaticMixClock=false;RevokeDoseCutoff();RevokePreparedOpening();RevokeSupplyAPurge();
  if(ControlTargets.AutomaticAction==1)ReceiverOpen=ControlTargets.ReceiverOpen=false;
  if(ControlTargets.AutomaticAction==2)MixerEnabled=ControlTargets.MixerEnabled=false;
  ControlTargets.DoseFinalizeRevision=ControlTargets.DoseCaptureRevision=0;ControlTargets.DoseDeadline=0;ControlTargets.DoseFullStock=false;
 ControlTargets.BatchTransitionRevision=ControlTargets.BatchTransitionCapture=0;ControlTargets.AutomaticAction=0;ControlTargets.AutomaticActionRevision=ControlTargets.AutomaticBatchRevision=0;}
 if(Run){AutomaticCancelStopPending=false;AwaitingOperationStart=false;HasOperatedSinceInitialCharge=true;} // only a fresh explicit resume can supersede the cancelled run
 Running=ControlTargets.Running=Run;Revision=++ControlTargets.Revision;PublishControls();return true;
}
bool APowderPlantTest::RequestAllClosed(int64 Epoch,int64& Revision,FString& Reason,bool InitialBatchStop)
{
 if(!ValidateControl(Epoch,Reason))return false;
 if(!InitialBatchStop){
  if(ControlTargets.ExceptionBatch.IsValid())ControlTargets.ExceptionStoppedBatch=ControlTargets.ExceptionBatch;
  ControlTargets.ExceptionBatch.Invalidate();ControlTargets.ExceptionBatchFinished=false;
 }
 if(ControlTargets.MixRun)MixerEnabled=ControlTargets.MixerEnabled=false;
 ControlTargets.SpeedRevision=ControlTargets.MixRun=0;
 ControlTargets.RecoveryRevision=0;ControlTargets.AutomaticMixClock=false;
 RevokeDoseCutoff();
 ControlTargets.WeighingOpenRevision=0;ControlTargets.WeighingOpenLeaseUntil=0;
 ControlTargets.BatchCaptureRevision=ControlTargets.RequiredABatchRevision=0;
 ControlTargets.DoseFinalizeRevision=ControlTargets.DoseCaptureRevision=0;ControlTargets.DoseDeadline=0;ControlTargets.DoseFullStock=false;
 ControlTargets.BatchTransitionRevision=ControlTargets.BatchTransitionCapture=0;ControlTargets.AutomaticAction=0;ControlTargets.AutomaticActionRevision=ControlTargets.AutomaticBatchRevision=0;ControlTargets.AutomaticDeadline=0;
 for(int32 I=0;I<SupplierOpen.Num();++I)SupplierOpen[I]=false;
 ControlTargets.ManualWeighingOpen=false;ControlTargets.InletDose={};ControlTargets.ProcessInletTargets=0;ControlTargets.Suppliers=0;WeighingHopperOpen=ControlTargets.WeighingOpen=false;
 ControlTargets.TransferPressureId=ControlTargets.TransferPressureRevision=0;ControlTargets.TransferPressureDeadline=0;
 // Cancel every previous pressure target in the same mailbox as closing/stop/resume.
 // The source pressure model already cuts requested-closed flow before the occupied disk can close.
 ControlTargets.SupplierPa.Reset();ControlTargets.GaugePressureRevision=0;ControlTargets.GaugePressurePa=FVector::ZeroVector;
 ControlTargets.SupplyAPurgeEnabled=false;ControlTargets.SupplyAPurgeGaugePa=0;ControlTargets.SupplyAPurgeRevision=0;ControlTargets.SupplyAPurgeLeaseUntil=0;
 ControlTargets.ReceiverAirRequested=false;ReceiverOpen=ControlTargets.ReceiverOpen=false;MixerEnabled=ControlTargets.MixerEnabled=false;
 // One atomic mailbox update: no running batch can see the old opening/rotation targets with this resume.
 if(InitialBatchStop)HasOperatedSinceInitialCharge=true;
 AwaitingOperationStart=false;
 Running=ControlTargets.Running=true;Revision=++ControlTargets.Revision;PublishControls();return true;
}


bool APowderPlantTest::SetSupplyAPurge(bool PressureCommand,double Value,int64 Epoch,int64& Revision,FString& Reason,int32 Supplier)
{
 if(!ValidateControl(Epoch,Reason))return false;
 const auto S=GetSimulationSnapshot();
 if(Supplier<0||Supplier>=6||!PlantPurgeFor(S,Supplier).Supported){Reason=TEXT("이 해석 구성은 선택한 공급 연결부 공기를 지원하지 않습니다.");return false;}
 if(S.Execution!=EPlantExecutionState::Running||!Running){Reason=TEXT("계산 재개 후 새 연결부 공기 요청을 적용하세요.");return false;}
 if(!FMath::IsFinite(Value)||(PressureCommand?(Value<0||Value>1000):(Value!=0&&Value!=1))){Reason=TEXT("연결부 공기 압력은 0~1 kPa(g), 시작/정지는 0 또는 1만 지원합니다.");return false;}
 if(Supplier!=ControlTargets.SupplyPurgeSupplier&&(ControlTargets.SupplyAPurgeEnabled||ControlTargets.SupplyAPurgeGaugePa!=0||AnyPlantPurge(S,[](const auto& P){return P.AppliedEnabled||P.AppliedGaugePa!=0;}))){Reason=TEXT("기존 연결부 공기 차단 확인 후 다른 공급기를 선택하세요.");return false;}
 const bool Enable=PressureCommand?ControlTargets.SupplyAPurgeEnabled:Value!=0;
 const double Pa=PressureCommand?Value:(Enable?ControlTargets.SupplyAPurgeGaugePa:0);
 if(Enable&&(ControlTargets.Suppliers||S.AppliedSupplierMask||ControlTargets.WeighingOpen||S.AppliedHopperOpen||Pa<=ControlTargets.GaugePressurePa.Y))
 {Reason=TEXT("모든 공급 밸브와 칭량 출구 닫힘, 칭량보다 높은 공기 압력 설정을 확인하세요.");return false;}
 if(Enable)ControlTargets.ReceiverAirRequested=false;
 ControlTargets.SupplyPurgeSupplier=Supplier;ControlTargets.SupplyAPurgeEnabled=Enable;ControlTargets.SupplyAPurgeGaugePa=Pa;Revision=++ControlTargets.Revision;
 ControlTargets.SupplyAPurgeRevision=(!PressureCommand&&!Enable)?0:Revision;
 ControlTargets.SupplyAPurgeLeaseUntil=ControlTargets.SupplyAPurgeRevision?FPlatformTime::Seconds()+2.:0;
 PublishControls();return true;
}
void APowderPlantTest::MaintainSupplyAPurge(int64 Revision,bool KeepAlive)
{
 if(Revision!=ControlTargets.SupplyAPurgeRevision||!Runtime)return;
 if(KeepAlive&&PlantPurgeFor(GetSimulationSnapshot(),ControlTargets.SupplyPurgeSupplier).CancelledRevision<Revision){ControlTargets.SupplyAPurgeLeaseUntil=FPlatformTime::Seconds()+2.;PublishControls();}
 else RevokeSupplyAPurge();
}
void APowderPlantTest::RevokeSupplyAPurge()
{
 if(!ControlTargets.SupplyAPurgeRevision&&!ControlTargets.SupplyAPurgeEnabled&&ControlTargets.SupplyAPurgeGaugePa==0)return;
 ControlTargets.SupplyAPurgeEnabled=false;ControlTargets.SupplyAPurgeGaugePa=0;ControlTargets.SupplyAPurgeRevision=0;ControlTargets.SupplyAPurgeLeaseUntil=0;
 ++ControlTargets.Revision;PublishControls();
}

bool APowderPlantTest::CaptureInitialABatch(int64 Epoch,int64& Revision,FString& Reason,int32 Supplier)
{
 if(!ValidateControl(Epoch,Reason))return false;
 const auto S=GetSimulationSnapshot();const auto& B=S.SupplyABatch;
 if(!B.Supported||!B.Valid||B.CaptureRevision||!S.SequentialBatch.Materials.IsValidIndex(Supplier)||S.SequentialBatch.Materials[Supplier].InitialCount<=0||S.SequentialBatch.Materials[Supplier].SourceCount!=S.SequentialBatch.Materials[Supplier].AvailableCount()||B.ForeignCount||
    S.Execution!=EPlantExecutionState::Paused||S.AppliedSupplierMask||S.AppliedHopperOpen||S.AppliedReceiverOpen)
 {Reason=TEXT("정지 확인된 초기 A 배치를 작업자에서 확정해야 합니다. 초기화 상태를 확인하세요.");return false;}
 Revision=++ControlTargets.Revision;ControlTargets.BatchSupplier=Supplier;ControlTargets.BatchCaptureRevision=Revision;PublishControls();return true;
}
void APowderPlantTest::CancelAutomaticControls()
{
 // Same stop mailbox cancels supplier/WH/purge intents before releasing the owner.
 int64 Revision;FString Reason;if(RequestAllClosed(SnapshotEpoch,Revision,Reason))AutomaticCancelStopPending=true;
}

bool APowderPlantTest::FinalizeADose(double TargetKg,double ToleranceKg,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,bool FullStock)
{
 if(!ValidateControl(Epoch,Reason))return false;const auto S=GetSimulationSnapshot();
 Reason=PlantDose::Validate(TargetKg,ToleranceKg,S.ModelParticleMassKg,S.SupplyABatch.InitialKg);if(!Reason.IsEmpty())return false;
 if(CaptureRevision<=0||S.SupplyABatch.CaptureRevision!=CaptureRevision||S.SupplyABatch.DoseFinalized||
    !FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||!Running||S.Execution!=EPlantExecutionState::Running)
 {Reason=TEXT("현재 배치의 실행·초기화·계량 확정 조건을 확인할 수 없습니다.");return false;}
 Revision=++ControlTargets.Revision;ControlTargets.DoseFinalizeRevision=Revision;ControlTargets.DoseCaptureRevision=CaptureRevision;
 ControlTargets.DoseFullStock=FullStock;ControlTargets.DoseTargetKg=TargetKg;ControlTargets.DoseToleranceKg=ToleranceKg;ControlTargets.DoseDeadline=Deadline;PublishControls();return true;
}

bool APowderPlantTest::TransitionBatch(bool Combine,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,int32 Supplier)
{
 if(!ValidateControl(Epoch,Reason))return false;const auto S=GetSimulationSnapshot();
 if(CaptureRevision<=0||S.SupplyABatch.CaptureRevision!=CaptureRevision||!S.SupplyABatch.DoseFinalized||
  !FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||!Running||S.Execution!=EPlantExecutionState::Running){Reason=TEXT("현재 배치의 원료 전환 조건 미확인");return false;}
 Revision=++ControlTargets.Revision;ControlTargets.BatchSupplier=Supplier;ControlTargets.BatchTransitionRevision=Revision;ControlTargets.BatchTransitionCapture=CaptureRevision;
 ControlTargets.BatchAdditive=false;ControlTargets.BatchCombine=Combine;ControlTargets.BatchTransitionDeadline=Deadline;PublishControls();return true;
}

bool APowderPlantTest::BeginAdditive(bool Scheduled,double Delay,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,int32 Supplier)
{
 if(!ValidateControl(Epoch,Reason))return false;const auto S=GetSimulationSnapshot();
 if(CaptureRevision<=0||S.SupplyABatch.CaptureRevision!=CaptureRevision||!S.SequentialBatch.Combined||S.SequentialBatch.AdditiveActive||
    !FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()||!FMath::IsFinite(Delay)||Delay<0||!Running||S.Execution!=EPlantExecutionState::Running){
  Reason=TEXT("첨가제 전환의 실행·초기화·A·B 배치 조건 미확인");return false;
 }
 Revision=++ControlTargets.Revision;ControlTargets.BatchSupplier=Supplier;ControlTargets.BatchTransitionRevision=Revision;ControlTargets.BatchTransitionCapture=CaptureRevision;
 ControlTargets.BatchAdditive=true;ControlTargets.BatchCombine=false;ControlTargets.AdditiveScheduled=Scheduled;ControlTargets.AdditiveDelaySeconds=Delay;
 ControlTargets.BatchTransitionDeadline=Deadline;PublishControls();return true;
}

bool APowderPlantTest::RecoverBatch(int64 Capture,int64 Epoch,FGuid Request,int64& Revision,FString& Reason,double Deadline)
{
 if(!ValidateControl(Epoch,Reason))return false;
 const auto S=GetSimulationSnapshot();
 if(!Request.IsValid()||S.Execution!=EPlantExecutionState::Paused||ControlTargets.Running||Capture<=0||S.SupplyABatch.CaptureRevision!=Capture||
    !S.Recovery.Valid||!S.Recovery.ForeignIds.IsEmpty()||!FMath::IsFinite(Deadline)||Deadline<=FPlatformTime::Seconds()){
  Reason=TEXT("재개 금지: 정지 완료·현재 배치·공급원 이력 확인 필요");return false;
 }
 Revision=++ControlTargets.Revision;ControlTargets.RecoveryRevision=Revision;ControlTargets.RecoveryCapture=Capture;
 ControlTargets.RecoveryRequestId=Request;ControlTargets.RecoveryDeadline=Deadline;PublishControls();return true;
}

// Retained opt-in demonstration path. UI v2 controls bind only to the physical solver.
void APowderPlantTest::ResetDemoSimulation(){Stop();Error.Empty();PressureApplied=false;RunLogPath.Empty();PhysicalSeconds=ActualRate=0;Generation=0;DisplayedParticleCount=SolverParticleCount=0;CurrentPhase=0;DemoAutoStage=-1;AppliedSupplierMask=0;WeighingHopperOpen=AppliedHopperOpen=false;ReceiverOpen=AppliedReceiverOpen=MixerEnabled=false;InWeighingHopper=InReceiver=InMixer=0;try{
  if(RegulatedPressureEnabled){powder::validate_plant_pressure_targets({SupplyGaugePa,WeighingGaugePa,ReceiverGaugePa});powder::plant_pressure_preset(PressureStage);if(SectionTest!=0)throw std::runtime_error("regulated pressure needs full plant");}
  InitializeSuppliers();for(int i=0;i<SupplierOpen.Num();++i)SupplierOpen[i]=false;
  if(!DemoRealtime&&(!std::isfinite(FixedDt)||FixedDt<1e-6||FixedDt>2.5e-5||ContactIterations<4||ContactIterations>32||!std::isfinite(StageTimeoutSeconds)||StageTimeoutSeconds<=0))throw std::runtime_error("invalid plant test controls");
  powder::plant_discharge_ready(0,1,0,MinimumReceiverFraction,ReceiverTransferSeconds);
  FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/DataDirectory);auto P=ReadDemoCharge(Root/TEXT("test_charge.csv"),ParticleRadiusM);ParticleCount=int32(P.size());int Types=0;for(auto A:P)Types=FMath::Max(Types,int(A.w)+1);
  while(Groups.Num()<Types){auto*G=NewObject<UInstancedStaticMeshComponent>(this);G->SetupAttachment(RootComponent);G->SetCollisionEnabled(ECollisionEnabled::NoCollision);G->SetCastShadow(false);G->RegisterComponent();AddInstanceComponent(G);Groups.Add(G);}
  auto*Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/Particles/SM_GrainSphere.SM_GrainSphere"));if(!Mesh)Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Sphere.Sphere"));auto*Mat=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/ProcessPlant_20261111_LowPoly/Particles/M_BulkFlow.M_BulkFlow"));FLinearColor Colors[3]{FLinearColor(.9,.025,.01),FLinearColor(.01,.2,.9),FLinearColor(.9,.7,.01)};
  for(int I=0;I<Groups.Num();++I){auto*G=Groups[I].Get();G->ClearInstances();G->SetStaticMesh(Mesh);if(Mat){G->SetMaterial(0,Mat);if(auto*M=G->CreateDynamicMaterialInstance(0))M->SetVectorParameterValue(TEXT("Tint"),Colors[I%3]);}}

  const int Copies=DemoRealtime?FMath::Clamp(DemoVisualCopies,1,10):1;
  const double RadiusScale=1./std::cbrt(double(Copies)),Diameter=Mesh->GetBounds().BoxExtent.GetMax()*2;
  VisualScale=FVector(200.*ParticleRadiusM*RadiusScale/Diameter);VisualOffsets.Reset(Copies);
  for(int K=0;K<Copies;++K){double Z=1.-2.*(K+.5)/Copies,R=std::sqrt(1-Z*Z),Phi=K*2.399963229728653;VisualOffsets.Add(Copies==1?FVector::ZeroVector:FVector(R*std::cos(Phi),R*std::sin(Phi),Z)*(100*ParticleRadiusM*(1-RadiusScale)));}
  InstanceTransforms.SetNum(Groups.Num());TArray<int32> Counts;Counts.Init(0,Groups.Num());for(const auto& A:P)++Counts[int(A.w)];
  for(int I=0;I<Groups.Num();++I)InstanceTransforms[I].Reserve(Counts[I]*Copies);
  FillParticleTransforms(P,VisualOffsets,VisualScale,InstanceTransforms);
  for(int I=0;I<Groups.Num();++I){Groups[I]->AddInstances(InstanceTransforms[I],false,false,false);DisplayedParticleCount+=Groups[I]->GetInstanceCount();}
  SolverParticleCount=DemoRealtime?ParticleCount/8:ParticleCount;
  Stage=FString::Printf(TEXT("Initial charge: %d particles"),ParticleCount);if(HasActorBegunPlay()){powder::GranularConfig C;C.backend=static_cast<powder::GranularBackend>(ComputeBackend);C.cuda_ptx_file=TCHAR_TO_UTF8(*FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("SourceAssets/PowderCUDA/plant_sm89.ptx")));C.plant=true;C.plant_threaded=true;C.kernel_optimize=true;C.plant_data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));if(FVector(C.plant_data[1].x,C.plant_data[1].y,C.plant_data[1].z).Equals(MixerPivotM,.0001)==false)throw std::runtime_error("mixer pivot differs from collision data");C.plant_wall_mode=(C.plant_data[10].x==2&&C.plant_data[13].z>0&&C.plant_data[13].w>0)?(P.size()>=3000?5u:3u):0u;if(int(C.plant_data[11].x)!=SectionTest)throw std::runtime_error("section mode/data mismatch");C.radius=ParticleRadiusM;C.count=unsigned(P.size());C.dt=DemoRealtime?1.f/120:float(FixedDt);C.iterations=DemoRealtime?1u:unsigned(ContactIterations);auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));for(auto V:Rotor)if(V.Actor)V.Actor->SetActorTransform(V.Initial);DemoRuntime=new FPlantDemoRuntime(std::move(C),std::move(P),std::move(Routes),StageTimeoutSeconds,MinimumReceiverFraction,ReceiverTransferSeconds,Running,TestPressureDropPa,0,MixerBoundsMinM,MixerBoundsMaxM,RegulatedPressureEnabled,{SupplyGaugePa,WeighingGaugePa,ReceiverGaugePa},PressureStage,PressureManualOverride,DemoRealtime);RunLogPath=DemoRuntime->LogPath;}
 }catch(const std::exception&E){Error=UTF8_TO_TCHAR(E.what());Running=false;}}

void APowderPlantTest::BeginDemoPlay(){Super::BeginPlay();if(DemoRealtime){FParse::Value(FCommandLine::Get(),TEXT("DemoBenchmarkSeconds="),DemoTestSeconds);FParse::Value(FCommandLine::Get(),TEXT("DemoBenchmarkOutput="),DemoOutput);if(DemoTestSeconds>0){Running=false;DemoFrames.Empty();DemoWarmFrames=0;}}if(GEngine)GEngine->RemoveOnScreenDebugMessage(3101);if(auto*FPS=IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))){PreviousMaxFPS=FPS->GetFloat();AppliedMaxFPS=30.f;FPS->Set(AppliedMaxFPS,ECVF_SetByCode);}FParse::Value(FCommandLine::Get(),TEXT("PlantSmokeSeconds="),SmokeSeconds);FParse::Value(FCommandLine::Get(),TEXT("PlantWallLimit="),SmokeWallLimit);SmokeStart=FPlatformTime::Seconds();if(SmokeSeconds>0)Running=false;CacheRotor();ValveVisuals.Empty();for(TActorIterator<AActor>It(GetWorld());It;++It){if(auto*C=Cast<APlantVisibilityController>(*It))Display=C;const FString N=It->GetActorNameOrLabel();if((N.StartsWith(TEXT("V101"))&&N.EndsWith(TEXT("_Disc")))||N==TEXT("ASSUMED_VT_MovingGate")||N==TEXT("BV272_210_Disc")||N==TEXT("BV272_212_Disc_hub")||N==TEXT("BV122_210_Disc")||N==TEXT("BV122_212_Disc_hub"))ValveVisuals.Add(*It);}ResetSimulation();}

void APowderPlantTest::ShowDemo(){if(!DemoRuntime)return;std::unique_lock<std::mutex>L(DemoRuntime->Mutex);if(!DemoRuntime->Error.empty()){Error=UTF8_TO_TCHAR(DemoRuntime->Error.c_str());Running=false;}if(Generation==DemoRuntime->Generation)return;Generation=DemoRuntime->Generation;ComputeDevice=UTF8_TO_TCHAR(DemoRuntime->Device.c_str());PressureApplied=DemoRuntime->Ready;AppliedGaugePa=FVector(DemoRuntime->AppliedState.applied.supply,DemoRuntime->AppliedState.applied.weighing,DemoRuntime->AppliedState.applied.receiver);WeighingRegulatorM3s=DemoRuntime->AppliedState.weighing_regulator_m3s;TransferFlowM3s=DemoRuntime->AppliedState.transfer_m3s;PhysicalSeconds=DemoRuntime->Time;ActualRate=DemoRuntime->Wall>0?PhysicalSeconds/DemoRuntime->Wall:0;InWeighingHopper=DemoRuntime->WH;InReceiver=DemoRuntime->RH;InMixer=DemoRuntime->MX;CurrentPhase=DemoRuntime->Phase;AppliedSupplierMask=DemoRuntime->OpenSuppliers;AppliedHopperOpen=DemoRuntime->HopperOpen;AppliedReceiverOpen=DemoRuntime->ReceiverOpen;Stage=DemoRuntime->Phase==0?TEXT("공급기 → 칭량 호퍼"):DemoRuntime->Phase==1?TEXT("공급기 → 칭량 → 수취부 (연결 유동)"):TEXT("수신기 → 혼합기");
 const auto DisplayPoints=DemoRuntime->Points;const float DisplayAngle=DemoRuntime->Angle;L.unlock();
 FillParticleTransforms(DisplayPoints,VisualOffsets,VisualScale,InstanceTransforms);
 // UE 5.8 tracks instance-transform changes automatically. Demo mode avoids
 // recreating the entire scene proxy for each frame; other modes keep their path.
 for(int I=0;I<Groups.Num();++I)Groups[I]->BatchUpdateInstancesTransforms(0,InstanceTransforms[I],false,!DemoRealtime,true);
 for(auto V:ValveVisuals)if(V){const FString N=V->GetActorNameOrLabel();const int SupplierIndex=N.Len()>4?int(N[4]-TCHAR('A')):-1;bool Open=(N.StartsWith(TEXT("V101"))&&SupplierIndex>=0&&SupplierIndex<SupplierOpen.Num()&&CurrentPhase<2&&((AppliedSupplierMask&(uint32(1)<<SupplierIndex))!=0))||(N.StartsWith(TEXT("ASSUMED"))&&AppliedHopperOpen&&CurrentPhase<2)||(N.StartsWith(TEXT("BV272"))&&AppliedReceiverOpen);V->SetActorHiddenInGame(Open||(Display&&Display->ViewMode==EPlantViewMode::Hidden));}
 FQuat Q(FVector(1,0,0),-DisplayAngle);FVector Pivot(MixerPivotM.X*100,-MixerPivotM.Y*100,MixerPivotM.Z*100);for(auto V:Rotor)if(V.Actor){FTransform X=V.Initial;X.SetLocation(Pivot+Q.RotateVector(V.Initial.GetLocation()-Pivot));X.SetRotation(Q*V.Initial.GetRotation());V.Actor->SetActorTransform(X);}}

void APowderPlantTest::TickDemoRuntime(float D){Super::Tick(D);if(DemoRealtime)TickDemo(D);if(SmokeSeconds>0&&++SmokeWarmFrames==10){Running=true;SmokeStart=FPlatformTime::Seconds();if(Display)Display->HideEquipment();}if(auto*PC=GetWorld()->GetFirstPlayerController()){if(PC->WasInputKeyJustPressed(EKeys::SpaceBar))Running=!Running;if(PC->WasInputKeyJustPressed(EKeys::R))ResetSimulation();if(PC->WasInputKeyJustPressed(EKeys::O))ExportSnapshot();if(auto*Camera=Cast<ACameraActor>(PC->GetViewTarget())){int View=-1;if(PC->WasInputKeyJustPressed(EKeys::One))View=0;if(PC->WasInputKeyJustPressed(EKeys::Two))View=1;if(PC->WasInputKeyJustPressed(EKeys::Three))View=2;if(PC->WasInputKeyJustPressed(EKeys::Four))View=3;if(View>=0){FVector Targets[]{FVector(0,-140,260),FVector(0,0,115),FVector(300,0,275),FVector(MixerPivotM.X*100,-MixerPivotM.Y*100,MixerPivotM.Z*100)};FVector Target=Targets[View];Camera->SetActorLocation(Target+FVector(80,View==0?300:150,60));Camera->SetActorRotation((Target-Camera->GetActorLocation()).Rotation());}}}if(DemoRuntime){if(RegulatedPressureEnabled){try{DemoRuntime->RequestPressure({SupplyGaugePa,WeighingGaugePa,ReceiverGaugePa},PressureStage,PressureManualOverride);}catch(const std::exception&E){PressureMessage=UTF8_TO_TCHAR(E.what());}}DemoRuntime->Run=Running;DemoRuntime->Drop=TestPressureDropPa;DemoRuntime->RPM=MixerEnabled?MixerRPM:0;uint32 Mask=0;for(int i=0;i<SupplierOpen.Num();++i)if(SupplierOpen[i])Mask|=uint32(1)<<i;DemoRuntime->RequestedSuppliers=Mask;DemoRuntime->RequestedHopper=WeighingHopperOpen;DemoRuntime->RequestedReceiver=ReceiverOpen;}LastShow+=D;if(DemoRealtime||LastShow>.1){Show();LastShow=0;}if(SmokeSeconds>0){if(!SmokeShot&&PhysicalSeconds>=SmokeSeconds*.4){if(auto*PC=GetWorld()->GetFirstPlayerController())if(auto*Camera=Cast<ACameraActor>(PC->GetViewTarget())){FVector Target(-60,-140,267);Camera->SetActorLocation(Target+FVector(30,300,60));Camera->SetActorRotation((Target-Camera->GetActorLocation()).Rotation());}FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("PlantFlowPreview.png"),true,false);SmokeShot=true;}
 if(PhysicalSeconds>=SmokeSeconds||!Error.IsEmpty()||FPlatformTime::Seconds()-SmokeStart>SmokeWallLimit){ExportSnapshot();FString Report=FString::Printf(TEXT("{\"count\":%d,\"physical_s\":%.9g,\"actual_rate\":%.9g,\"wh\":%d,\"rh\":%d,\"mixer\":%d,\"failed\":%s}"),ParticleCount,PhysicalSeconds,ActualRate,InWeighingHopper,InReceiver,InMixer,Error.IsEmpty()&&PhysicalSeconds>=SmokeSeconds?TEXT("false"):TEXT("true"));FFileHelper::SaveStringToFile(Report,*(FPaths::ProjectSavedDir()/TEXT("PlantSmoke.json")));if(!Error.IsEmpty())FFileHelper::SaveStringToFile(Error,*(FPaths::ProjectSavedDir()/TEXT("PlantSmokeError.txt")));Stop();Running=false;FPlatformMisc::RequestExitWithStatus(false,Error.IsEmpty()&&PhysicalSeconds>=SmokeSeconds?0:1);SmokeSeconds=0;}}}

TSharedRef<SWidget> APowderPlantTest::BuildDemoPanel(){
 if(SupplierOpen.IsEmpty()){try{InitializeSuppliers();}catch(const std::exception&E){Error=UTF8_TO_TCHAR(E.what());}}
 const TWeakObjectPtr<APowderPlantTest> Weak(this);
 TSharedRef<SVerticalBox> Panel=SNew(SVerticalBox);
 Panel->AddSlot().AutoHeight().Padding(0,0,0,8)[BuildPressurePanel()];
 if(SectionTest>0){const TCHAR*Names[]{TEXT(""),TEXT("공급기 → 칭량호퍼 | 칭량부 시험 흡입압"),TEXT("칭량호퍼 → 수취부 | 칭량부 대기압·수취부 시험 흡입압"),TEXT("수취부 → 혼합기 | 양쪽 대기압·중력 배출"),TEXT("혼합기 내부 | 공기 이송 없음")};Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(Names[FMath::Clamp(SectionTest,0,4)]))];}
 if(DataDirectory.Contains(TEXT("ProcessPlantHybrid")))Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(TEXT("혼합 충돌 시험: 관·연결부 메시 / 호퍼·혼합기 OBB")))];
 if(DataDirectory.Contains(TEXT("ProcessPlantOBB")))Panel->AddSlot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(TEXT("OBB 통로 근사 시험 · 원본 형상과 다름")))];
 Panel->AddSlot().AutoHeight().Padding(0,0,0,6)[SNew(STextBlock).Text_Lambda([Weak](){if(!Weak.IsValid())return FText::GetEmpty();return FText::FromString(Weak->DemoRealtime?FString::Printf(TEXT("시연용 · 목표 1배속 · 표시 %d / 계산 %d"),Weak->DisplayedParticleCount,Weak->SolverParticleCount):TEXT("시뮬레이션 정보"));})];
 Panel->AddSlot().AutoHeight()[SNew(STextBlock).WrapTextAt(350).Text_Lambda([Weak](){
  if(!Weak.IsValid())return FText::GetEmpty();const auto*P=Weak.Get();const int VisualFactor=FMath::Max(1,P->VisualOffsets.Num());
  return FText::FromString(FString::Printf(TEXT("시간 %.3f초 | 실제 속도 %.4f배\n입자 %d개 | %s\n칭량 %d · 수신기 %d · 혼합기 %d\n통로/기타 %d | %s"),P->PhysicalSeconds,P->ActualRate,P->DisplayedParticleCount,*(P->SectionTest>0?FString::Printf(TEXT("구간 %d 독립 시험"),P->SectionTest):P->Stage),P->InWeighingHopper*VisualFactor,P->InReceiver*VisualFactor,P->InMixer*VisualFactor,(P->ParticleCount-P->InWeighingHopper-P->InReceiver-P->InMixer)*VisualFactor,P->Running?TEXT("계산 중"):TEXT("일시정지")));
 })];
 if(SectionTest==0||SectionTest==1)Panel->AddSlot().AutoHeight().Padding(0,8,0,4)[SNew(STextBlock).Text(FText::FromString(TEXT("공급기 밸브 · 시작/초기화 시 모두 닫힘")))];
 for(int32 I=0;I<SupplierOpen.Num()&&(SectionTest==0||SectionTest==1);++I){
  Panel->AddSlot().AutoHeight().Padding(0,2)[SNew(SHorizontalBox)
   + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak,I](){
    if(!Weak.IsValid()||!Weak->SupplierOpen.IsValidIndex(I))return FText::GetEmpty();
    bool Want=Weak->SupplierOpen[I],Open=(Weak->AppliedSupplierMask&(uint32(1)<<I))!=0;
    const TCHAR*State=Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기 (입자 통과 중)"):TEXT("닫힘"));
    return FText::FromString(FString::Printf(TEXT("공급기 %c · %s"),TCHAR('A'+I),State));
   })]
   + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
    .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->HasActorBegunPlay()&&Weak->CurrentPhase<2&&Weak->Error.IsEmpty();})
    .OnClicked_Lambda([Weak,I](){if(Weak.IsValid())Weak->ToggleSupplier(I);return FReply::Handled();})
    [SNew(STextBlock).Text_Lambda([Weak,I](){return FText::FromString(Weak.IsValid()&&Weak->SupplierOpen.IsValidIndex(I)&&Weak->SupplierOpen[I]?TEXT("닫기"):TEXT("열기"));})]]];
 }
 if(SectionTest==0||SectionTest==2)Panel->AddSlot().AutoHeight().Padding(0,8,0,0)[SNew(SHorizontalBox)
  + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak](){
   if(!Weak.IsValid())return FText::GetEmpty();bool Want=Weak->WeighingHopperOpen,Open=Weak->AppliedHopperOpen;
   const TCHAR*State=Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기 (입자 통과 중)"):TEXT("닫힘"));
   return FText::FromString(FString::Printf(TEXT("공용 칭량 호퍼 · %s"),State));
  })]
  + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
   .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->HasActorBegunPlay()&&Weak->CurrentPhase<2&&Weak->Error.IsEmpty();})
   .OnClicked_Lambda([Weak](){if(Weak.IsValid())Weak->ToggleWeighingHopper();return FReply::Handled();})
   [SNew(STextBlock).Text_Lambda([Weak](){return FText::FromString(Weak.IsValid()&&Weak->WeighingHopperOpen?TEXT("닫기"):TEXT("열기"));})]]];
 for(int Control=0;Control<2;++Control){
  if(SectionTest!=0&&!(Control==0?SectionTest==3:(SectionTest==3||SectionTest==4)))continue;
  Panel->AddSlot().AutoHeight().Padding(0,6,0,0)[SNew(SHorizontalBox)
   + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([Weak,Control](){
    if(!Weak.IsValid())return FText::GetEmpty();
    if(Control==1)return FText::FromString(FString::Printf(TEXT("혼합기 · %s (%.1f RPM)"),Weak->MixerEnabled?TEXT("가동 요청"):TEXT("정지"),Weak->MixerRPM));
    bool Want=Weak->ReceiverOpen,Open=Weak->AppliedReceiverOpen;
    return FText::FromString(FString::Printf(TEXT("수취부 → 혼합기 · %s"),Want?(Open?TEXT("열림"):TEXT("열림 대기")):(Open?TEXT("닫힘 대기"):TEXT("닫힘"))));
   })]
   + SHorizontalBox::Slot().AutoWidth()[SNew(SButton).IsFocusable(false).ContentPadding(FMargin(14,5))
    .IsEnabled_Lambda([Weak](){return Weak.IsValid()&&Weak->HasActorBegunPlay()&&Weak->Error.IsEmpty();})
    .OnClicked_Lambda([Weak,Control](){if(Weak.IsValid()){if(Control)Weak->ToggleMixer();else Weak->ToggleReceiver();}return FReply::Handled();})
    [SNew(STextBlock).Text_Lambda([Weak,Control](){return FText::FromString(Control?(Weak.IsValid()&&Weak->MixerEnabled?TEXT("정지"):TEXT("시작")):(Weak.IsValid()&&Weak->ReceiverOpen?TEXT("닫기"):TEXT("열기")));})]]];
 }
 Panel->AddSlot().AutoHeight().Padding(0,8,0,0)[SNew(STextBlock).WrapTextAt(350).Text(FText::FromString(DemoRealtime?TEXT("1~4: 장치 확대 | Space: 일시정지\nR: 초기화 | O: 입자 저장\n시연용 근사 모델 · 정밀 분체 해석 아님"):TEXT("1~4: 장치 확대 | Space: 일시정지\nR: 초기화 | O: 입자 저장\n관로 압력 근사 + GPU 입자 시험 · 미보정")))];
 Panel->AddSlot().AutoHeight().Padding(0,4)[SNew(STextBlock).WrapTextAt(350).ColorAndOpacity(FLinearColor(1,.25,.2)).Text_Lambda([Weak](){return Weak.IsValid()?FText::FromString(Weak->Error):FText::GetEmpty();})];
 if(DemoRealtime)Panel->AddSlot().AutoHeight().Padding(0,8)[SNew(SButton).OnClicked_Lambda([Weak](){if(Weak.IsValid()){Weak->DemoAutoCycle=!Weak->DemoAutoCycle;Weak->DemoAutoStage=-1;}return FReply::Handled();})[SNew(STextBlock).Text_Lambda([Weak](){return FText::FromString(Weak.IsValid()&&Weak->DemoAutoCycle?TEXT("자동 시연 중 · 수동으로 전환"):TEXT("자동 시연 시작"));})]];
 return SNew(SBox).WidthOverride(360)[Panel];
}

bool APowderPlantTest::ExportSnapshotToFile(const FString& FilePath){if(DemoRealtime){if(!DemoRuntime)return false;std::ostringstream S;S<<std::setprecision(12)<<"sim_s,id,species,x_m,y_m,z_m\n";{std::lock_guard<std::mutex> L(DemoRuntime->Mutex);unsigned Id=0;for(auto A:DemoRuntime->Points)S<<DemoRuntime->Time<<','<<Id++<<','<<A.w<<','<<A.x<<','<<A.y<<','<<A.z<<'\n';}return FFileHelper::SaveStringToFile(UTF8_TO_TCHAR(S.str().c_str()),*FilePath);}if(!Runtime)return false;std::ostringstream S;S<<std::setprecision(12)<<"sim_s,id,species,x_m,y_m,z_m\n";{std::lock_guard<std::mutex>L(Runtime->Mutex);unsigned Id=0;for(auto A:Runtime->Points)S<<Runtime->Time<<','<<Id++<<','<<A.w<<','<<A.x<<','<<A.y<<','<<A.z<<'\n';}return FFileHelper::SaveStringToFile(UTF8_TO_TCHAR(S.str().c_str()),*FilePath);}
