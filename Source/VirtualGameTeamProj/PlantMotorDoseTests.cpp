#include "PlantWorkerDose.h"
#include "PlantSupplyABatch.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMotorDoseLedger,"ProcessUI.MotorDose.ClosureAndWeighing",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FMotorDoseLedger::RunTest(const FString&)
{
 const FString Root=FPaths::ProjectDir()/TEXT("SourceAssets/PlantRevision1125/Simulation");
 powder::GranularConfig C;C.plant=true;C.plant_powered_valves=true;C.radius=.002f;C.count=111;
 C.plant_data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
 const auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));
 const auto Gates=powder::plant_supplier_gates(C.plant_data);
 FPlantTransferSettings Limits;FPlantTransferTelemetry Mass(C,Routes,Limits);
 FPlantFeedPreparation Prep(C,Routes,Mass,Limits.StableSimulationSeconds,true);
 const double Target=100*Mass.ForSource(3);
 TArray<int32> Labels;Labels.Init(3,110);Labels.Add(4);
 std::vector<powder::Grain> P;
 for(int32 I:Labels){auto G=C.plant_data[Gates[I]];G.z+=.15f;P.push_back(G);}
 std::vector<powder::PlantActuatorState> Valves(8);
 Prep.TrackPoweredGates(P,Labels,Valves,0);
 FPlantSupplyABatch B(C,Labels,Mass,Prep,true);
 if(!TestTrue(TEXT("D capture, E separately retained"),B.Capture(P,0,10,3)))return false;
 const powder::Grain WH{0,0,1,0};
 auto Pipe=C.plant_data[Gates[3]];Pipe.z-=.04f;
 TestEqual(TEXT("D connector below actual gate"),Prep.SupplyPath(Pipe),3);
 Valves[3].angle_rad=UE_HALF_PI;
 std::fill_n(P.begin(),96,Pipe);Prep.TrackPoweredGates(P,Labels,Valves,.9);
 std::fill_n(P.begin(),90,WH);std::fill_n(P.begin()+90,6,Pipe);
 B.SupplyCloseRequested(P,1,11);B.SupplyCloseRequested(P,1.1,12);
 TestEqual(TEXT("96 passed at first close request"),B.Recovery.Materials[3].PassedIds.Num(),96);
 auto Moving=B;auto All=P;std::fill_n(All.begin(),100,WH);Moving.Observe(All,2);
 TestFalse(TEXT("all arrived while still moving"),Moving.FinalizeDose(All,3,10,15,Target,0));
 std::fill_n(P.begin()+96,4,Pipe);Prep.TrackPoweredGates(P,Labels,Valves,1.9);B.SupplyClosed(P,2,11);
 TestTrue(TEXT("four additional crossings"),FMath::IsNearlyEqual(B.Snapshot().ClosingExtraKg,4*Mass.ForSource(3),1e-12));
 TestEqual(TEXT("original request retained"),B.Snapshot().SupplyCloseRequestedSeconds,1.);
 TestEqual(TEXT("physical closure retained"),B.Snapshot().SupplyClosedSeconds,2.);
 std::fill_n(P.begin()+90,9,WH);B.Observe(P,2.5);
 auto One=B;TestFalse(TEXT("one residual blocks finalization"),One.FinalizeDose(P,3.5,10,16,Target,0));
 P[99]=WH;B.Observe(P,4);auto Unstable=B;
 TestFalse(TEXT("arrival alone is insufficient"),Unstable.FinalizeDose(P,4,10,17,Target,0));
 auto Wrong=B;auto Contaminated=P;Contaminated.back()=WH;Wrong.Observe(Contaminated,4.5);
 TestFalse(TEXT("foreign E cannot enter D dose"),Wrong.FinalizeDose(Contaminated,5,10,18,Target,0));
 auto Over=B;TestFalse(TEXT("extra crossings above target rejected"),Over.FinalizeDose(P,5,10,19,Target-2*Mass.ForSource(3),Mass.ForSource(3)*.5));
 TestTrue(TEXT("rejected actual mass retained"),FMath::IsNearlyEqual(Over.Snapshot().DoseFinalKg,Target,1e-12));
 TestTrue(TEXT("100 arrived, worker finalizes"),B.FinalizeDose(P,5,10,20,Target,0));
 TestEqual(TEXT("100 distinct final IDs"),B.Recovery.Materials[3].SelectedIds.Num(),100);
 TestEqual(TEXT("10 remain upstream D"),B.Snapshot().InventorySourceCount,10);
 AddInfo(FString::Printf(TEXT("supplier=D capture=10 requested=1s WH=90 connector=6 closed=2s passed=100 extra=4 final=5s WH=%d mass_g=%.9f"),B.Snapshot().TotalCount,B.Snapshot().DoseFinalKg*1000));
 return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPoweredGateTrajectory,"ProcessUI.MotorDose.RotatingDiscPassage",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FPoweredGateTrajectory::RunTest(const FString&)
{
 const FString Root=FPaths::ProjectDir()/TEXT("SourceAssets/PlantRevision1125/Simulation");
 powder::GranularConfig C;C.plant=true;C.plant_powered_valves=true;C.radius=.002f;C.count=2;
 C.plant_data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
 const auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));
 FPlantTransferTelemetry Mass(C,Routes,{});
 FPlantFeedPreparation G(C,Routes,Mass,.5,true);
 const TArray<int32> Labels={3,3};
 std::vector<powder::PlantActuatorState> V(8);
 std::vector<powder::Grain> P={{-1.19999992847f,-1.39999997616f,3.10219979286f,0},
     {-1.19999992847f,-1.40419995785f,3.10219979286f,0}};
 G.TrackPoweredGates(P,Labels,V,0);
 FPlantSupplyABatch B(C,Labels,Mass,G,true);
 if(!TestTrue(TEXT("D captured before feeding"),B.Capture(P,0,10,3)))return false;
 FPlantControlTargets Cmd;Cmd.Revision=Cmd.DoseCutoffRevision=11;Cmd.DoseCutoffRequestId=FGuid::NewGuid();
 Cmd.DoseCutoffBatch=10;Cmd.DoseCutoffSupplier=3;Cmd.DoseCutoffEpoch=1;Cmd.Suppliers=8;Cmd.Running=true;
 const double Kg=Mass.ForSource(3);Cmd.DoseCutoffTargetKg=Kg;Cmd.DoseCutoffDeadline=200;
 FPlantWorkerDose Cut(true);Cut.Sync(Cmd,3,10,0,100,Kg,2*Kg);Cut.Opened(3,.01);
 using Phase=FPlantFeedPreparation::EPassage;
 P[1]={-1.19999992847f,-1.41491794586f,2.22999930382f,0};V[3].angle_rad=FMath::DegreesToRadians(19.585386f);
 G.TrackPoweredGates(P,Labels,V,2.3950399395);B.Observe(P,2.3950399395);
 TestTrue(TEXT("recorded ID 1 rests on finite upper face"),G.Passage(1)==Phase::Upstream);
 TestEqual(TEXT("no confirmed ID on disc"),B.Recovery.Materials[3].PassedIds.Num(),0);
 TestEqual(TEXT("no connector residual on disc"),B.Snapshot().ConnectorCount,0);
 TestFalse(TEXT("recorded contact does not trigger close"),Cut.ObserveMotor(B.Recovery.Materials[3].PassedIds.Num()*Kg,0,2,2.3950399395,103,2));
 V[3].angle_rad=0;P[1].z=2.234998703f;G.TrackPoweredGates(P,Labels,V,4.790239879);
 TestFalse(TEXT("return from contact no passage"),G.HasPassageHistory(1));
 V[3].angle_rad=FMath::DegreesToRadians(89.9f);G.TrackPoweredGates(P,Labels,V,5);
 TestFalse(TEXT("plate rotates beside stationary particle"),G.HasPassageHistory(1));
 P[1].z-=.012f;G.TrackPoweredGates(P,Labels,V,5.1);
 TestTrue(TEXT("moving inside swept throat is pending"),G.Passage(1)==Phase::Observing);
 P[1].z-=.003f;G.TrackPoweredGates(P,Labels,V,5.15);
 TestTrue(TEXT("cleared a finite rim within the swept envelope"),G.Passage(1)==Phase::Passed);
 P[1].z-=.032f;G.TrackPoweredGates(P,Labels,V,5.2);B.Observe(P,5.2);
 G.TrackPoweredGates(P,Labels,V,5.2);B.Observe(P,5.2);
 TestTrue(TEXT("one real crossing at almost full opening, repeated frame"),B.Recovery.Materials[3].PassedIds==TArray<int32>{1});
 P[1].z+=.10f;G.TrackPoweredGates(P,Labels,V,5.3);B.Observe(P,5.3);
 TestTrue(TEXT("reverse retains history and blocks weighing"),G.HasPassageHistory(1)&&!B.Snapshot().Valid&&!B.Snapshot().Error.IsEmpty());
 FString ReplayPath;
 if(FParse::Value(FCommandLine::Get(),TEXT("SupplyGateReplay="),ReplayPath)){
  TArray<FString> Lines;
  if(!TestTrue(TEXT("prior GPU coordinates available"),FFileHelper::LoadFileToStringArray(Lines,*ReplayPath)&&Lines.Num()>1))return false;
  FPlantFeedPreparation Replay(C,Routes,Mass,.5,true);
  FPlantWorkerDose ReplayCut(true);ReplayCut.Sync(Cmd,3,10,0,100,Kg,2*Kg);ReplayCut.Opened(3,.01);
  bool EverPassed=false,EverClosed=false;double PrevTime=-1,PrevAngle=0;
  for(const FString& Line:Lines){
   TArray<FString> Fields;Line.ParseIntoArray(Fields,TEXT(","));
   if(Fields.Num()!=8){AddError(TEXT("invalid D replay row"));return false;}
   const double T=FCString::Atod(*Fields[0]);
   V[3].angle_rad=FMath::DegreesToRadians(FCString::Atof(*Fields[1]));
   const auto Previous=P;
   for(int32 Id=0;Id<2;++Id)P[Id]={FCString::Atof(*Fields[2+3*Id]),FCString::Atof(*Fields[3+3*Id]),FCString::Atof(*Fields[4+3*Id]),0};
   Replay.TrackPoweredGates(P,Labels,V,T);
   const int32 N=int32(Replay.HasPassageHistory(0))+int32(Replay.HasPassageHistory(1));
   std::vector<powder::Grain> Vel(2);
   if (PrevTime>=0 && T>PrevTime) {
    const double Dt=T-PrevTime;V[3].omega_rad_s=(V[3].angle_rad-PrevAngle)/Dt;
    for(int32 Id=0;Id<2;++Id)Vel[Id]={float((P[Id].x-Previous[Id].x)/Dt),float((P[Id].y-Previous[Id].y)/Dt),float((P[Id].z-Previous[Id].z)/Dt),0};
   }
   PrevTime=T;PrevAngle=V[3].angle_rad;V[3].power_fraction=1;
   const auto F=Replay.ForecastClosing(3,Vel,V[3],C.small_valve,C.dt);
   EverPassed|=N>0;EverClosed|=ReplayCut.ObserveMotor(N*Kg,F.Kg,2-N,T,101,1);
  }
  TestFalse(TEXT("entire previous D trace has no confirmed passage"),EverPassed);
  TestFalse(TEXT("entire previous D trace does not trigger a close"),EverClosed);
  AddInfo(FString::Printf(TEXT("D replay: %d matched GPU frames, passed=%d requested_close=%d"),Lines.Num(),EverPassed,EverClosed));
 }
 FPlantFeedPreparation TestGate(C,Routes,Mass,.5,true);
 const auto Gate=C.plant_data[powder::plant_supplier_gates(C.plant_data)[3]];
 P={Gate,Gate};for(auto& Point:P)Point.z+=.1f;
 TestGate.TrackPoweredGates(P,Labels,V,0);
 V[3].angle_rad=FMath::DegreesToRadians(45.f);V[3].omega_rad_s=.14f;V[3].power_fraction=1;
 P[1].y-=.01999f;P[1].z=Gate.z-.013f;TestGate.TrackPoweredGates(P,Labels,V,1);
 std::vector<powder::Grain> Vel(2);
 TestEqual(TEXT("stationary grain ignored"),TestGate.ForecastClosing(3,Vel,V[3],C.small_valve,C.dt).Count,0);
 Vel[1].z=-.1f;
 const auto F=TestGate.ForecastClosing(3,Vel,V[3],C.small_valve,C.dt);
 TestEqual(TEXT("one approaching ID in closing window"),F.Count,1);
 TestFalse(TEXT("prediction does not mutate passage"),TestGate.HasPassageHistory(1));
 FPlantWorkerDose Early(true);Early.Sync(Cmd,3,10,0,100,Kg,2*Kg);Early.Opened(3,.01);
 TestTrue(TEXT("zero confirmed plus one predicted requests close"),Early.ObserveMotor(0,F.Kg,2,1,101,1));
 TestFalse(TEXT("same estimate cannot repeat close"),Early.ObserveMotor(0,F.Kg,2,1.1,102,2));
 auto Cancel=Cmd;Cancel.DoseCutoffRevision=0;Cancel.Revision++;
 Early.Sync(Cancel,3,10,1.2,103,Kg,2*Kg);
 TestFalse(TEXT("cancelled estimate cannot issue command"),Early.ObserveMotor(0,F.Kg,2,1.3,104,3));
 FPlantWorkerDose All(true);All.Sync(Cmd,3,10,0,100,Kg,Kg);All.Opened(3,.01);
 TestFalse(TEXT("entire inventory: an approaching final grain still on the plate must clear it"),All.ObserveMotor(0,F.Kg,1,1,101,1));
 TestTrue(TEXT("entire inventory: close once the final grain actually passes"),All.ObserveMotor(Kg,0,0,1.1,102,2));
 FPlantFeedPreparation Reset(C,Routes,Mass,.5,true);Reset.TrackPoweredGates(P,Labels,V,0);
 TestFalse(TEXT("new charge clears old history"),Reset.HasPassageHistory(1));
 return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMotorRimApproachReplay,"ProcessUI.MotorDose.MovingChordReplay",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FMotorRimApproachReplay::RunTest(const FString&)
{
 const FString Root=FPaths::ProjectDir()/TEXT("SourceAssets/PlantRevision1125/Simulation");
 powder::GranularConfig C;C.plant=true;C.plant_powered_valves=true;C.radius=.002f;C.count=1;C.dt=1.e-5f;
 C.plant_data=powder::read_plant_data(TCHAR_TO_UTF8(*(Root/TEXT("runtime.plant"))));
 const auto Routes=powder::read_plant_routes(TCHAR_TO_UTF8(*(Root/TEXT("runtime.routes"))));
 const auto Gates=powder::plant_supplier_gates(C.plant_data);
 FPlantTransferTelemetry Mass(C,Routes,{});
 auto Forecast=[&](int Supplier,float Angle,const powder::Grain& Position,const powder::Grain& Velocity){
  FPlantFeedPreparation Prep(C,Routes,Mass,.5,true);
  std::vector<powder::PlantActuatorState> Valves(8);
  const TArray<int32> Source={Supplier};
  auto Initial=C.plant_data[Gates[Supplier]];Initial.z+=.10f;
  Prep.TrackPoweredGates({Initial},Source,Valves,0);
  auto& Drive=Valves[Supplier];Drive.angle_rad=Angle;Drive.omega_rad_s=.1428f;Drive.power_fraction=1;
  Prep.TrackPoweredGates({Position},Source,Valves,1);
  return Prep.ForecastClosing(Supplier,{Velocity},Drive,C.small_valve,C.dt).Count;
 };
 TestEqual(TEXT("A ID 4 moves towards a wider chord before reaching the rim"),
     Forecast(0,.872926831f,{-1.188662648f,1.383583069f,2.217941284f,0},{-.004226364f,-.002825473f,-.012222332f,0}),0);
 TestEqual(TEXT("A ID 4 overlaps the adjacent projected rim even though its centre chord clears"),
     Forecast(0,.873132825f,{-1.188662648f,1.383583069f,2.217930079f,0},{-.004023217f,-.003172561f,-.012369119f,0}),0);
 TestEqual(TEXT("previous GPU D passage still clears its rim"),
     Forecast(3,.761232555f,{-1.199999928f,-1.419995666f,2.217071295f,0},{.001730512f,-.000107750f,-.042075906f,0}),1);
 return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMotorDosePrediction,"ProcessUI.MotorDose.WorkerPredictionAndProtection",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FMotorDosePrediction::RunTest(const FString&)
{
 FPlantSimulationSnapshot S;S.RequestedSuppliers.Init(false,6);S.ValveActuators.SetNum(8);S.DoseCutoff.Supported=true;
 for(int32 I=0;I<6;++I){
  auto& V=S.ValveActuators[I];TestTrue(TEXT("end switch ready without brake"),PlantDoseValveReady(S,I));
  V.Closed=false;V.AngleDegrees=2;TestFalse(TEXT("two degrees is not closed"),PlantDoseValveReady(S,I));
  V.Closed=true;V.Tripped=true;TestFalse(TEXT("trip blocks even closed"),PlantDoseValveReady(S,I));V=FPlantValveActuatorSnapshot();
 }
 FPlantControlTargets C;C.Revision=C.DoseCutoffRevision=7;C.DoseCutoffRequestId=FGuid::NewGuid();C.DoseCutoffBatch=5;C.DoseCutoffSupplier=3;
 C.DoseCutoffEpoch=2;C.Suppliers=8;C.Running=true;C.DoseCutoffTargetKg=.1;C.DoseCutoffToleranceKg=.001;C.DoseCutoffDeadline=200;
 FPlantWorkerDose W(true);W.Sync(C,3,5,0,100,.001,.12);W.Opened(3,.01);
 TestFalse(TEXT("resume inventory not counted as fresh inflow"),W.ObserveMotor(.09,0,30,.5,101,2));
 TestTrue(TEXT("worker anticipates transit during closure"),W.ObserveMotor(.096,.005,24,1.,102,3));
 TestTrue(TEXT("positive finite predicted spill bounded by upstream inventory"),W.State.SpillKg>0&&W.State.SpillKg<=.024);
 TestEqual(TEXT("latch closes D without web refresh"),W.Requests(C),uint32(0));
 return true;
}
#endif
