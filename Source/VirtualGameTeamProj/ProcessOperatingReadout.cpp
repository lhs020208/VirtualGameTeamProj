#include "ProcessOperatingReadout.h"
#include "ProcessDisplay.h"
#include <limits>
#include "ProcessPlantBinding.h"

namespace {
using Stage=EProcessAutoStage;
FString Source(int32 I){return FString::Chr(TCHAR('A'+I));}
FString Quantity(int32 Count,double Kg){
 return FString::Printf(TEXT("%d개 / %s"),Count,*ProcessDisplay::Mass(Kg));
}
bool DoseStage(Stage S){
 switch(S){
 case Stage::OpenA:case Stage::Feeding:case Stage::CloseA:case Stage::SupplyZero:
 case Stage::PurgeReceiverBaseline:case Stage::PurgeWeigherBaseline:case Stage::PurgePressure:
 case Stage::PurgeStart:case Stage::Clearing:case Stage::PurgeStop:case Stage::WeighingStable:
 case Stage::FinalizeDose:case Stage::TransferPressure:case Stage::ReceiverPressure:case Stage::OpenWeigher:return true;
 default:return false;
 }
}
}

FString ProcessOperatingReadout::PressurePair(int32 Supplier,double SenderKPa,double ReceiverKPa,bool Applied)
{
 const auto Format=[Applied](double KPa,bool Gauge){
  if(!FMath::IsFinite(KPa))return FString(TEXT("미확인"));
  FString Value=ProcessDisplay::Number(KPa);
  if(KPa>0&&!Value.StartsWith(TEXT("<")))Value=TEXT("+")+Value;
  Value+=Gauge?TEXT(" kPa(g)"):TEXT(" kPa");
  if(Gauge&&Applied&&KPa==0)Value+=TEXT(" · 대기압");
  return Value;
 };
 const bool Feed=Supplier!=INDEX_NONE;
 const FString From=Feed?FString::Printf(TEXT("공급 %c"),'A'+Supplier):TEXT("WH-101 칭량");
 const FString To=Feed?TEXT("WH-101 칭량"):TEXT("RH-201 수취");
 return From+TEXT(" ")+Format(SenderKPa,true)+TEXT(" → ")+To+TEXT(" ")+Format(ReceiverKPa,true)+
     (Applied?TEXT(" · 호퍼 사이 차압 "):TEXT(" · 목표 차압 "))+Format(SenderKPa-ReceiverKPa,false);
}

FString ProcessOperatingReadout::HopperPressures(const FString& Equipment,const FProcessControlMachine& M,
 const FProcessAutoSnapshot& Run,const FProcessAutoSettings& Settings,double Now)
{
 const auto& S=M.Snapshot;
 const bool Fresh=M.Fresh(Now)&&S.Error.IsEmpty()&&S.PressureControlEnabled;
 const bool Running=Run.Active&&Run.Epoch==S.Epoch&&Run.Connection==M.Connection;
 const auto& Feed=Running?Run.LockedFeedPressurePa:Settings.FeedPressurePa;
 const auto& Sources=Running?Run.LockedSupplierFeedPa:Settings.SupplierFeedPa;
 const auto& Transfer=Running?Run.LockedTransferPressurePa:Settings.TransferPressurePa;
 TArray<int32,TInlineAllocator<7>> Routes;
 const int32 Selected=ProcessPlantBinding::SupplierIndex(Equipment);
 if(Selected!=INDEX_NONE)Routes.Add(Selected);
 else if(Equipment==TEXT("receiver"))Routes.Add(INDEX_NONE);
 else if(Equipment==TEXT("weigher")){
  // A closed supply outlet can still be clearing into WH-101. Use the process stage then.
  using E=EProcessAutoStage;
  switch(Running?Run.Stage:E::Idle){
  case E::SupplyPressure: case E::FeedPressure: case E::FeedReceiverBaseline:
  case E::OpenFeedInlet: case E::OpenA: case E::Feeding: case E::CloseA: case E::SupplyZero:
  case E::OpenPurgeInlet: case E::PurgePressure: case E::PurgeWeigherBaseline: case E::PurgeReceiverBaseline:
  case E::PurgeStart: case E::Clearing: case E::PurgeStop: case E::CloseFeedInlet: case E::WeighingStable:
  case E::FinalizeDose: case E::RecoveryClearPressure:
   if(Run.ActiveSupplier>=0&&Run.ActiveSupplier<6)Routes.Add(Run.ActiveSupplier);
   break;
  case E::TransferPressure: case E::ReceiverPressure: case E::OpenReceiverInlet: case E::OpenWeigher:
  case E::Transferring: case E::CloseWeigher: case E::CloseReceiverInlet: Routes.Add(INDEX_NONE);break;
  default:
   if(Fresh)for(int32 I=0;I<6;++I)if(S.AppliedSupplierMask&(1u<<I))Routes.Add(I);
   if(Routes.IsEmpty()||S.AppliedHopperOpen)Routes.Add(INDEX_NONE);
  }
 }else return {};
 if(Routes.IsEmpty())return TEXT("현재 공급 경로 미확인 · 호퍼 사이 차압 미확인 · 계산 유량 미확인");
 const double Unknown=std::numeric_limits<double>::quiet_NaN();
 const bool Applied=Fresh&&S.AppliedPressureValid;
 TArray<FString> Lines;
 for(const int32 I:Routes){
  const bool Supply=I!=INDEX_NONE;
  const double Sender=Supply?(Sources.IsValidIndex(I)?Sources[I]:Feed.X):Transfer.Y;
  Lines.Add(TEXT("레시피 목표 · ")+PressurePair(I,Sender/1000.,(Supply?Feed.Y:Transfer.Z)/1000.,false));
  const double RequestedFrom=Fresh?(Supply?S.SupplierPressure(I,false):S.RequestedGaugePressurePa.Y)/1000.:Unknown;
  const double RequestedTo=Fresh?(Supply?S.RequestedGaugePressurePa.Y:S.RequestedGaugePressurePa.Z)/1000.:Unknown;
  auto RequestValue=[](double KPa)->FString{
   if(!FMath::IsFinite(KPa))return TEXT("미확인");
   return FString(KPa>0?TEXT("+"):TEXT(""))+ProcessDisplay::Number(KPa)+TEXT(" kPa(g)");
  };
  Lines.Add(TEXT("현재 유효 요청 · ")+RequestValue(RequestedFrom)+TEXT(" → ")+RequestValue(RequestedTo));
  const double From=Applied?(Supply?S.SupplierPressure(I,true):S.AppliedGaugePressurePa.Y)/1000.:Unknown;
  const double To=Applied?(Supply?S.AppliedGaugePressurePa.Y:S.AppliedGaugePressurePa.Z)/1000.:Unknown;
  double Flow=Unknown;
  if(Fresh&&Supply){
   const auto* V=S.SupplyValvePressures.FindByPredicate([I](const auto& P){return P.Supplier==I;});
   if(V&&V->FlowValid)Flow=V->FlowM3s;
  }else if(Fresh&&S.Transfer.CarrierFlowValid)Flow=S.Transfer.CalculatedCarrierFlowM3s;
  Lines.Add(TEXT("현재 적용 · ")+PressurePair(I,From,To,true)+TEXT(" · 계산 유량 ")+
      (FMath::IsFinite(Flow)?ProcessDisplay::Number(Flow)+TEXT(" m³/s"):FString(TEXT("미확인"))));
 }
 return FString::Join(Lines,TEXT("\n"));
}

FString ProcessOperatingReadout::Valve(const FPlantSimulationSnapshot& S,int32 I)
{
 const int32 Suppliers=S.RequestedSuppliers.Num();
 if(I<0||I>=S.ExpectedValveCount())return TEXT("현재 위치 미확인");
 if(I>=Suppliers+2&&!S.HasInlet(I-Suppliers-2))return TEXT("현재 위치 미확인");
 if(!S.ValveActuators.IsEmpty()){
  if(!S.ValveActuators.IsValidIndex(I))return TEXT("현재 위치 미확인");
  const auto& V=S.ValveActuators[I];
  if(V.Tripped)return TEXT("과부하 정지");
  if(S.ClosureGuardMask&(1u<<I))
   return FMath::IsFinite(V.AngleDegrees)?TEXT("닫힘 보호 · ")+ProcessDisplay::Number(V.AngleDegrees)+TEXT("°"):FString(TEXT("닫힘 보호 · 각도 미확인"));
  const bool Request=I<Suppliers?S.RequestedSuppliers[I]:I==Suppliers?S.RequestedHopperOpen:I==Suppliers+1?S.RequestedReceiverOpen:bool(S.RequestedInlets&(1u<<(I-Suppliers-2)));
  if(V.Closed)return Request?TEXT("열기 요청 · 현재 닫힘"):TEXT("닫힘 확인");
  if(V.Open)return Request?TEXT("열림 확인"):TEXT("닫기 요청 · 현재 열림");
  if(!FMath::IsFinite(V.AngleDegrees))return TEXT("각도 미확인");

  if(PlantValveAtPartialTarget(V))return PlantValveStatus(V);
  const bool Closing=V.AngularSpeedDegrees<0||(V.AngularSpeedDegrees==0&&!Request);
  return FString(PlantMeteredClosing(S,I)?TEXT("계량을 위해 닫는 중"):Closing?TEXT("닫는 중"):TEXT("여는 중"))+TEXT(" · ")+ProcessDisplay::Number(V.AngleDegrees)+TEXT("°");
 }
 const bool Open=I<Suppliers?(S.AppliedSupplierMask&(1<<I))!=0:I==Suppliers?S.AppliedHopperOpen:S.AppliedReceiverOpen;
 return Open?TEXT("열림"):TEXT("닫힘");
}

namespace {
FString AutomaticVTGuide(const FProcessControlMachine& M,const FProcessAutoSnapshot& Run)
{
 const auto& S=M.Snapshot;
 const int32 VT=S.RequestedSuppliers.Num();
 switch(Run.Stage){
 case Stage::OpenFeedInlet:case Stage::OpenA:case Stage::Feeding:case Stage::CloseA:
  return TEXT("원료 공급 완료 대기");
 case Stage::OpenReceiverInlet:
  if(!S.IsInletOpen(6))return TEXT("RH-201 입구 BV122 열림 확인 대기 · ")+ProcessOperatingReadout::Valve(S,VT+2+6);
  return TEXT("RH-201 입구 BV122 열림 확인 · VT 개방 순서 대기");
 case Stage::OpenWeigher:{
  if(S.InletCount==7&&!S.IsInletOpen(6))return TEXT("RH-201 입구 BV122 열림 확인 대기");
  const auto* Request=M.History.Find(Run.PendingRequest);
  const auto& Prep=S.FeedPreparation;
  if(Request&&Request->PreparedOpening&&Request->Revision>0&&Request->Revision==Prep.RequestRevision&&
     Prep.State!=EPlantFeedPreparationState::Idle&&Prep.State!=EPlantFeedPreparationState::Opened&&
     Prep.State!=EPlantFeedPreparationState::Ready&&!Prep.Reason.IsEmpty())
   return ProcessDisplay::CompactText(Prep.Reason);
  if(!S.RequestedHopperOpen)return TEXT("VT 열기 요청 대기");
  return TEXT("VT ")+ProcessOperatingReadout::Valve(S,VT);
 }
 case Stage::Transferring:case Stage::CloseWeigher:
  return TEXT("VT ")+ProcessOperatingReadout::Valve(S,VT)+TEXT(" · ")+FProcessAutoRun::StageText(Run.Stage);
 default:return FProcessAutoRun::StageText(Run.Stage);
 }
}
}

FString ProcessOperatingReadout::ManualStartGuide(const FProcessControlMachine& M,const FProcessAutoSnapshot& Run,
 EProcessCommand Command,double Now)
{
 const auto& S=M.Snapshot;
 const bool VT=Command==EProcessCommand::Valve;
 const FString Id=VT?TEXT("weigher"):TEXT("receiver");
 if(!M.Connected)return TEXT("설비 연결을 확인하세요.");
 if(S.Validity==EPlantValueValidity::Error||S.Execution==EPlantExecutionState::Fault||!S.Error.IsEmpty())
  return TEXT("해석 오류 · 작업자 상태를 확인하세요.");
 if(!M.Fresh(Now))return TEXT("현재 상태 미확인 · 최신 작업자 응답을 기다리세요.");
 if(M.IsStopping())return TEXT("전체 정지 진행 중 · 장비의 정지 응답을 기다리세요.");
 if(Run.Active||M.AutomationActive){
  if(VT&&Run.Active&&Run.Epoch==S.Epoch&&Run.Connection==M.Connection)
   return TEXT("자동 운전 중 · 수동 열기 제한 · ")+AutomaticVTGuide(M,Run);
  return TEXT("자동 배치 실행 중입니다. 수동 조치가 필요하면 전체 정지를 선택하세요.");
 }
 if(M.InStartupStandby())return TEXT("설정 대기 중입니다. 수동 운전 시작 후 장비를 조작하세요.");
 if(!M.ManualGranted)return TEXT("수동 조작을 위해 전체 정지 완료를 먼저 확인하세요.");
 if(S.Execution==EPlantExecutionState::Paused)return TEXT("계산이 일시정지돼 있습니다. 계산만 재개한 뒤 조작하세요.");
 if(S.Execution!=EPlantExecutionState::Running||!S.RequestedRunning)return TEXT("계산 실행 상태가 확인될 때까지 기다리세요.");

 const FString Block=M.UnavailableReason(Id,Command,1,Now);
 if(!VT&&S.RequestedReceiverDischargeAir&&PlantControl::ReceiverAirStartReason(S).IsEmpty()){
  const auto Reading=ReceiverDischarge(S,true);
  if(Reading.FlowKnown&&S.ReceiverDischargeFlowM3s>0)return Reading.Air;
  return TEXT("배출 공압 시작 요청됨 · 작업자의 유량 확인을 기다리세요.");
 }
 if(!Block.IsEmpty())return Block;
 if(VT&&S.ValveActuators.IsValidIndex(S.RequestedSuppliers.Num())&&S.ValveActuators[S.RequestedSuppliers.Num()].Tripped)
  return TEXT("WH-101 출구 VT 과부하 정지 · 구동기 상태를 확인하세요.");
 if(!VT)return TEXT("배출 공압 시작 가능");
 if(S.RequestedHopperOpen)return TEXT("VT ")+Valve(S,S.RequestedSuppliers.Num());
 return TEXT("수동 운전 · 원료 공급 중에도 VT 열기를 요청할 수 있습니다.");
}

ProcessOperatingReadout::FReceiverDischarge ProcessOperatingReadout::ReceiverDischarge(const FPlantSimulationSnapshot& S,bool Fresh)
{
 FReceiverDischarge Result;
 if(!Fresh||S.Validity!=EPlantValueValidity::Valid||!S.Error.IsEmpty())return Result;

 const int32 Outlet=S.RequestedSuppliers.Num()+1;
 if(S.RequestedSuppliers.Num()>0&&S.ValveActuators.IsValidIndex(Outlet))
  Result.ValvePosition=Valve(S,Outlet);

 if(!S.ReceiverAssistFitted){
  Result.Air=TEXT("배출 공압 미지원");
  Result.Flow=TEXT("미지원");
 }else if(S.AppliedPressureValid&&FMath::IsFinite(S.ReceiverDischargeFlowM3s)&&S.ReceiverDischargeFlowM3s>=0){
  Result.FlowKnown=true;
  Result.Flow=ProcessDisplay::Number(S.ReceiverDischargeFlowM3s*1000.)+TEXT(" L/s");
  if(S.ReceiverDischargeFlowM3s>0)Result.Air=TEXT("배출 공압 작동 · ")+Result.Flow;
  else Result.Air=S.WorkerRequestedReceiverDischargeAir?TEXT("배출 공압 대기"):TEXT("배출 공압 정지");
 }

 const auto& Feed=S.MixerFeed;
 if(Feed.Supported&&Feed.Valid&&Feed.OpeningRevision>0&&Feed.StartedSimulationSeconds>=0&&
    (Feed.State==EPlantTransferState::Moving||Feed.State==EPlantTransferState::Complete)&&
    Feed.ObservedSimulationSeconds==S.PhysicalSeconds&&Feed.ObservedSimulationSeconds>=Feed.StartedSimulationSeconds&&
    FMath::IsFinite(Feed.MixerKg)&&Feed.MixerKg>=0)
  Result.Arrival=ProcessDisplay::Number(Feed.MixerKg*1000.)+TEXT(" g");
 return Result;
}

namespace {
FString Grams(double Kg){return ProcessDisplay::Number(Kg*1000)+TEXT(" g");}
FString Particles(int32 N){return FString::FromInt(N)+TEXT("개");}
FString GateReport(const FString& Name,const FPlantDoseGateReport& Gate)
{
 const auto Amount=[](int32 Count,double Kg)->FString{
  return Count>=0?Particles(Count)+TEXT(" / ")+Grams(Kg):FString(TEXT("미확인"));
 };
 const FString Request=Gate.RequestSeconds<0?FString(TEXT("미확인")):
     ProcessDisplay::Number(Gate.RequestSeconds)+TEXT("초 · ")+ProcessDisplay::Number(Gate.RequestDegrees)+TEXT("°");
 const FString Closed=Gate.ClosedSeconds<0?FString(TEXT("미확인")):ProcessDisplay::Number(Gate.ClosedSeconds)+TEXT("초");
 return Name+TEXT(" · 닫기 요청 ")+Request+TEXT(" · 예상 추가 ")+Amount(Gate.PredictedCount,Gate.PredictedKg)+
     TEXT(" · 실제 추가 ")+Amount(Gate.AdditionalCount,Gate.AdditionalKg)+TEXT(" · 실제 닫힘 ")+Closed;
}
}

ProcessOperatingReadout::FDose ProcessOperatingReadout::WeighingResult(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A,int32 I)
{
 FDose Out;
 if(!A.RunId.IsValid()||S.Epoch!=A.Epoch||!A.UsesSupplier(I)||!S.SequentialBatch.Materials.IsValidIndex(I))return Out;
 const auto& Material=S.SequentialBatch.Materials[I];
 const auto& R=Material.Weighing;
 const bool Capture=S.Validity==EPlantValueValidity::Valid&&A.BatchRevision>0&&A.BatchRevision==S.SupplyABatch.CaptureRevision;
 const bool Full=A.UsesFullStock(I);
 const int32 GoalCount=Full?Material.InitialCount:(A.LockedTargetCounts.IsValidIndex(I)?A.LockedTargetCounts[I]:0);
 const bool ByCount=Full||GoalCount>0;
 const double GoalKg=A.DoseFor(I,false);
 const auto* Entry=A.EntryFor(I);
 FString Name=Source(I);
 if(Entry&&!Entry->DisplayName.IsEmpty()&&Entry->DisplayName!=Name&&Entry->DisplayName!=TEXT("원료 ")+Name)Name+=TEXT(" (")+Entry->DisplayName+TEXT(")");
 const FString Goal=Full?(Capture?TEXT("전량 ")+Particles(GoalCount):FString(TEXT("전량 · 재고 미확인"))):
     ByCount?Particles(GoalCount):Grams(GoalKg)+TEXT(" ± ")+Grams(A.DoseFor(I,true));
 Out.Status=Name+TEXT(" · 목표 ")+Goal;
 const bool Accepted=Capture&&R.Capture>0&&Material.FinalSimulationSeconds>=0;
 const bool ActiveSample=Capture&&R.Capture==A.BatchRevision&&S.SequentialBatch.ActiveSupplier==I&&S.SequentialBatch.HasIndividualWeighingSource();
 const bool Rejected=ActiveSample&&R.Rejected;
 const bool Known=R.ArrivedCount>=0&&(Accepted||Rejected||(ActiveSample&&S.SupplyABatch.Valid&&R.Seconds==S.PhysicalSeconds));
 FString Verdict;
 if(Accepted){
  const bool Outside=ByCount?R.ArrivedCount!=GoalCount:FMath::Abs(R.ArrivedKg-GoalKg)>A.DoseFor(I,true)+1e-12;
  Verdict=Outside?TEXT("허용 범위 밖 · 실측량으로 계량 확정"):ByCount?TEXT("계량 확정"):TEXT("허용 범위 내 · 계량 확정");
 }
 else if(Rejected)Verdict=TEXT("계량 확정 거부");
 else if(A.RecoveryPending)Verdict=TEXT("계량 중단");
 else if(Known&&A.Active&&(R.AwaitingStability||A.Stage==Stage::WeighingStable))Verdict=TEXT("칭량 안정 대기");
 else Verdict=TEXT("계량 미확정");

 const FString Arrival=Known?(ByCount?Particles(R.ArrivedCount):Grams(R.ArrivedKg)):FString(TEXT("미확인"));
 FString Deviation=TEXT("편차 미확인");
 if(Known){
  const double Delta=ByCount?double(R.ArrivedCount-GoalCount):R.ArrivedKg-GoalKg;
  const FString Magnitude=ByCount?Particles(FMath::Abs(R.ArrivedCount-GoalCount)):Grams(FMath::Abs(Delta));
  Deviation=Delta==0?TEXT("목표 일치"):Magnitude+(Delta>0?TEXT(" 초과"):TEXT(" 미달"));
 }
 Out.Status+=(Accepted?TEXT(" → 최종 계량량 "):Rejected?TEXT(" → 도착 "):TEXT(" → 현재 도착 "))+Arrival+TEXT(" · ")+Deviation+TEXT(" · ")+Verdict;
 if(!Capture||R.Capture<=0||(!ActiveSample&&!Accepted))return Out;
 const FString Load=Known&&R.LoadSeconds>=0&&R.LoadSeconds==R.Seconds?Grams(R.LoadKg):FString(TEXT("미확인"));
 const FString Stamp=Known?ProcessDisplay::Number(R.Seconds)+TEXT(" 해석초"):FString(TEXT("미확인"));
 Out.Detail=Name+TEXT(" · 계량 작업 ")+LexToString(R.Capture)+TEXT(" · 관측 ")+Stamp+TEXT(" · WH-101 도착 ID 집계 ")+(Known?Particles(R.ArrivedCount)+TEXT(" / ")+Grams(R.ArrivedKg):FString(TEXT("미확인")))+
     TEXT(" · 계량 편차 ")+(Known?Deviation:FString(TEXT("미확인")))+TEXT(" · 같은 시각 가상 로드셀 ")+Load+TEXT("\n")+GateReport(TEXT("V101")+Source(I)+TEXT(" 공급 출구"),R.Outlet)+
     TEXT("\n")+GateReport(TEXT("V102")+Source(I)+TEXT(" 칭량 입구"),R.Inlet);
 return Out;
}

ProcessOperatingReadout::FDose ProcessOperatingReadout::Dose(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A)
{
 FDose Out;
 const auto& B=S.SupplyABatch;
 const int32 I=A.ActiveSupplier;
 if(!A.Active||!A.RunId.IsValid()||S.Epoch!=A.Epoch||!DoseStage(A.Stage)||I<0||I>=6)return Out;
 if(S.Validity!=EPlantValueValidity::Valid||!B.Valid||B.CaptureRevision<=0||A.BatchRevision!=B.CaptureRevision||I!=S.SequentialBatch.ActiveSupplier){
  Out.Status=TEXT("현재 공급 계량 데이터 확인 중");return Out;
 }
 const auto& P=PlantPurgeFor(S,I);
 const FString Name=Source(I),Position=Valve(S,I);
 const bool Known=P.Valid&&P.ResidualCount>=0;
 const auto* Report=S.SequentialBatch.Materials.IsValidIndex(I)?&S.SequentialBatch.Materials[I].Weighing:nullptr;
 const FString WH=Report&&Report->Capture==B.CaptureRevision&&Report->Seconds==S.PhysicalSeconds&&Report->ArrivedCount>=0?
     Quantity(Report->ArrivedCount,Report->ArrivedKg):FString(TEXT("미확인"));
 Out.Detail=TEXT("닫기 요청 후 추가 통과량 ")+(B.SupplyCloseRequestedRevision>0?ProcessDisplay::Mass(B.ClosingExtraKg):FString(TEXT("요청 전")))+
  TEXT(" · 연결부에 남은 양 ")+(Known?Quantity(P.ResidualCount,P.ResidualKg):FString(TEXT("미확인")))+TEXT(" · WH-101에 도착한 양 ")+WH;
 if(B.DoseFinalized){
  Out.Status=TEXT("WH-101 계량 확정 · ")+Quantity(B.TotalCount,B.DoseFinalKg);return Out;
 }
 if(B.SupplyClosedRevision>0 && Known && P.ResidualCount==0 && (A.Stage==Stage::WeighingStable||A.Stage==Stage::FinalizeDose)){
  Out.Status=A.Stage==Stage::FinalizeDose?TEXT("연결부 비움 · 작업자 계량 확정 대기"):TEXT("연결부 비움 · 칭량 안정 대기");
 }else{
  Out.Status=Name+TEXT(" 밸브 ")+Position;
  if(B.SupplyClosedRevision>0){
   Out.Status+=!Known?TEXT(" · 연결부 잔류 미확인"):P.ResidualCount>0?FString::Printf(TEXT(" · 연결부 %d개 남음"),P.ResidualCount):
       P.AppliedEnabled||P.RequestedEnabled?TEXT(" · 연결부 비움 · 공기 차단 확인 중"):TEXT(" · 연결부 비움");
  }
 }
 Out.Status+=TEXT(" · WH-101 현재량 ")+ProcessDisplay::Mass(S.WeighingMass.Kg,S.WeighingMass.Validity==EPlantValueValidity::Valid);
 return Out;
}

FString ProcessOperatingReadout::Stop(const FProcessControlMachine& M,double Now)
{
 const auto& S=M.Snapshot;
 if(!M.Connected||S.Validity!=EPlantValueValidity::Valid||S.PublishedWallSeconds<=0||Now<S.PublishedWallSeconds||Now-S.PublishedWallSeconds>2.)
  return M.StopStage==EProcessStopStage::Failed?
   TEXT("정지 실패 기록 · ")+M.StopFailureEquipment+TEXT(" · 현재 상태 미확인 · 연결과 최신 작업자 응답을 확인하세요."):
   FString(TEXT("정지 상태 미확인 · 연결과 최신 작업자 응답을 확인하세요."));
 FString Status=M.StopDescription();
 if(M.StopStage==EProcessStopStage::None)return Status;
 if(M.StopStage==EProcessStopStage::Complete&&S.Execution==EPlantExecutionState::Running)return Status;
 TArray<FString> Details;
 if(M.IsStopping()||M.StopStage==EProcessStopStage::Failed){
  int32 Closed=0;TArray<FString> Moving;
  for(int32 I=0;I<S.ValveActuators.Num();++I){
   const auto& V=S.ValveActuators[I];
   if(V.Closed&&!V.Tripped){++Closed;continue;}
   Moving.Add((I<S.RequestedSuppliers.Num()?Source(I):I==S.RequestedSuppliers.Num()?FString(TEXT("WH-101")):I==S.RequestedSuppliers.Num()+1?FString(TEXT("RH-201")):ProcessPlantBinding::ValveLabel(ProcessPlantBinding::InletId(I-S.RequestedSuppliers.Num()-2)))+TEXT(" ")+Valve(S,I));
  }
  if(!S.ValveActuators.IsEmpty())Details.Add(FString::Printf(TEXT("밸브 %d/%d개 닫힘"),Closed,S.ExpectedValveCount()));
  Details.Append(Moving);
  if(S.AppliedRPMValid&&S.AppliedRPM!=0)
   Details.Add(FString(S.MixerDrive.Supported&&S.MixerDrive.Tripped?TEXT("혼합기 과부하 정지 중"):TEXT("혼합기 감속 중"))+TEXT(" · 실제 ")+ProcessDisplay::Number(S.AppliedRPM)+TEXT(" RPM"));
  Details.Add(TEXT("확인 대기 · ")+M.UnconfirmedEquipment());
 }
 if(S.MixerDrive.Supported&&S.MixerDrive.Tripped&&S.AppliedRPMValid&&S.AppliedRPM==0)
  Details.Add(TEXT("MX-301 과부하 정지 · 실제 0 RPM · 부하를 확인하세요."));
 if(M.StopStage==EProcessStopStage::Failed){
  Details.Add(M.StopFailureEquipment);
  if(const auto* R=M.History.Find(M.StopRequest))Details.Add(R->Message);
  Details.Add(TEXT("장비와 연결을 확인한 뒤 전체 정지를 다시 요청하세요."));
 }
 Details.Remove(FString());
 return Details.IsEmpty()?Status:Status+TEXT(" · ")+FString::Join(Details,TEXT(" · "));
}

FString ProcessOperatingReadout::Movement(const FProcessAutoRun& Run,const FPlantSimulationSnapshot& S,bool Checked)
{
 if(!Checked)return TEXT("남은 양 확인 중");
 const auto& A=Run.State;const auto& B=S.SupplyABatch;
 const int32 I=S.SequentialBatch.ActiveSupplier;
 const auto Next=Run.RecoveryPlan(S);
 TArray<FString> Lines;
 if(A.MixerAppliedSimulationSeconds>=0&&A.MixingElapsedSeconds<A.MixingDurationSeconds)
  Lines.Add(TEXT("MX-301 · ")+ProcessDisplay::Number(A.TargetMixerRPM)+TEXT(" RPM으로 남은 ")+ProcessDisplay::Number(A.MixingDurationSeconds-A.MixingElapsedSeconds)+TEXT(" 해석초 혼합"));
 for(const auto& M:S.Recovery.Materials){
  if(M.Supplier<0||M.Supplier>=6||!A.UsesSupplier(M.Supplier))continue;
  const FString Hopper=Source(M.Supplier);
  const auto* Entry=A.EntryFor(M.Supplier);
  const FString Name=Entry&&!Entry->DisplayName.IsEmpty()&&Entry->DisplayName!=Hopper?Hopper+TEXT(" (")+Entry->DisplayName+TEXT(")"):Hopper;
  const FString Prefix=TEXT("원료 ")+Name+TEXT(" · ");
  if(Next==Stage::SupplyPressure&&M.Supplier==I){
   const double Remaining=A.UsesFullStock(I)?M.Source*S.SourceKg(I):
     FMath::Max(0.,A.DoseFor(I,false)-(B.ConnectorCount+B.WeighingCount)*S.SourceKg(I));
   Lines.Add(Prefix+Hopper+TEXT(" 공급호퍼 → WH-101 · 추가 공급 목표 ")+ProcessDisplay::Mass(Remaining));
  }
  if((Next==Stage::RecoveryClearPressure||Next==Stage::SupplyPressure)&&M.Supplier==I&&M.SupplyConnector>0)
   Lines.Add(Prefix+Hopper+FString::Printf(TEXT(" 연결부 → WH-101 · 남은 %d개"),M.SupplyConnector));
  if(Next==Stage::TransferPressure&&M.Supplier==I){
   if(M.Weighing>0)Lines.Add(Prefix+FString::Printf(TEXT("WH-101 → RH-201 · 남은 %d개"),M.Weighing));
   if(M.Pipe>0)Lines.Add(Prefix+FString::Printf(TEXT("이송 배관 → RH-201 · 남은 %d개"),M.Pipe));
  }
  if(Next==Stage::OpenReceiver){
   if(M.Receiver>0)Lines.Add(Prefix+FString::Printf(TEXT("RH-201 → MX-301 · 남은 %d개"),M.Receiver));
   if(M.MixerConnector>0)Lines.Add(Prefix+FString::Printf(TEXT("혼합기 연결부 → MX-301 · 남은 %d개"),M.MixerConnector));
  }
 }
 return Lines.IsEmpty()?FProcessAutoRun::StageText(Next)+TEXT(" · 보존된 배치에서 재개"):FString::Join(Lines,TEXT(" / "));
}

FString ProcessOperatingReadout::RecoveryGuidance(const FProcessAutoRun& Run,const FProcessControlMachine& M,
 double Now,bool Reviewed,const FString& RecoveryReason)
{
 const auto& A=Run.State;
 const auto& S=M.Snapshot;
 if(!A.RecoveryPending||A.Active||!A.RunId.IsValid()||A.Epoch!=S.Epoch||A.Connection!=M.Connection)
  return TEXT("남은 양 확인 중");
 if(!M.Fresh(Now))return TEXT("현재 입자 위치 미확인 · 연결과 최신 작업자 응답을 확인하세요.");
 const auto& R=S.Recovery;
 const auto& B=S.SupplyABatch;
 if(!R.ForeignIds.IsEmpty())return RecoveryReason;
 if(M.IsStopping()||M.StopStage==EProcessStopStage::Failed)return Stop(M,Now);
 if(Reviewed&&RecoveryReason.IsEmpty())return Movement(Run,S,true);
 if(S.Execution!=EPlantExecutionState::Running)
  return RecoveryReason.IsEmpty()?TEXT("남은 양 확인 중 · 배치 상태 확인을 누르세요."):RecoveryReason;

 const FString Action=TEXT(" · 자동 투입을 재개하려면 전체 정지 후 배치 상태 확인");
 const int32 I=S.SequentialBatch.ActiveSupplier;
 if(!B.Error.IsEmpty()||!S.Error.IsEmpty())return (!S.Error.IsEmpty()?S.Error:B.Error)+Action;
 if(!R.Supported||!R.Valid||!B.Valid||B.UnknownCount||B.ForeignCount||!R.Materials.IsValidIndex(I)||
    B.CaptureRevision<=0||B.CaptureRevision!=A.BatchRevision||!A.UsesSupplier(I)||
    R.ObservedSeconds<0||R.ObservedSeconds!=B.ObservedSimulationSeconds||R.ObservedSeconds!=S.PhysicalSeconds)
  return TEXT("현재 원료 위치·배치 기록 미확인")+Action;
 const auto& Live=R.Materials[I];
 if(A.StopConfirmedSeconds<0||!A.StopInventory.Valid||!A.StopInventory.Materials.IsValidIndex(I))
  return TEXT("정지 시점의 원료 기록 미확인")+Action;
 const auto& AtStop=A.StopInventory.Materials[I];
 if(Live.Supplier!=I||AtStop.Supplier!=I||Live.Unknown)
  return TEXT("현재 공급원·입자 위치 미확인")+Action;
 if(Live.PassedIds!=AtStop.PassedIds||Live.SelectedIds!=AtStop.SelectedIds||
    Live.SupplyConnectorIds!=AtStop.SupplyConnectorIds||Live.Weighing!=AtStop.Weighing||
    Live.Source!=AtStop.Source||Live.Pipe!=AtStop.Pipe||Live.Receiver!=AtStop.Receiver||
    Live.MixerConnector!=AtStop.MixerConnector||Live.Mixer!=AtStop.Mixer)
  return TEXT("정지 후 원료 위치 또는 입자 목록 변경")+Action;
 const FString Hopper=Source(I);
 if(!B.DoseFinalized&&Run.RecoveryPlan(S)==Stage::RecoveryClearPressure&&
    Live.SupplyConnector>0&&Live.SupplyConnectorIds.Num()==Live.SupplyConnector&&
    Live.PassedIds.Num()==Live.SupplyConnector+Live.Weighing&&
    B.ConnectorCount==Live.SupplyConnector&&B.WeighingCount==Live.Weighing)
  return FString::Printf(TEXT("자동 투입 대기 · %s 연결부 → WH-101 · 남은 %d개"),*Hopper,Live.SupplyConnector)+Action;
 return FString::Printf(TEXT("마지막 정지 시 확인한 양 · %s 연결부 %d개 / WH-101 %d개"),
                        *Hopper,AtStop.SupplyConnector,AtStop.Weighing)+Action;
}
