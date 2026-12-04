#include "ProcessOperatingReadout.h"
#include "ProcessDisplay.h"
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

FString ProcessOperatingReadout::Valve(const FPlantSimulationSnapshot& S,int32 I)
{
 const int32 Suppliers=S.RequestedSuppliers.Num();
 if(I<0||I>=S.ExpectedValveCount())return TEXT("현재 위치 미확인");
 if(I>=Suppliers+2&&!S.HasInlet(I-Suppliers-2))return TEXT("현재 위치 미확인");
 if(!S.ValveActuators.IsEmpty()){
  if(!S.ValveActuators.IsValidIndex(I))return TEXT("현재 위치 미확인");
  const auto& V=S.ValveActuators[I];
  if(V.Tripped)return TEXT("과부하 정지");
  const bool Request=I<Suppliers?S.RequestedSuppliers[I]:I==Suppliers?S.RequestedHopperOpen:I==Suppliers+1?S.RequestedReceiverOpen:bool(S.RequestedInlets&(1u<<(I-Suppliers-2)));
  if(V.Closed)return Request?TEXT("열기 요청 · 현재 닫힘"):TEXT("닫힘 확인");
  if(V.Open)return Request?TEXT("열림 확인"):TEXT("닫기 요청 · 현재 열림");
  if(!FMath::IsFinite(V.AngleDegrees))return TEXT("각도 미확인");

  const bool Closing=V.AngularSpeedDegrees<0||(V.AngularSpeedDegrees==0&&!Request);
  return FString(PlantMeteredClosing(S,I)?TEXT("계량을 위해 닫는 중"):Closing?TEXT("닫는 중"):TEXT("여는 중"))+TEXT(" · ")+ProcessDisplay::Number(V.AngleDegrees)+TEXT("°");
 }
 const bool Open=I<Suppliers?(S.AppliedSupplierMask&(1<<I))!=0:I==Suppliers?S.AppliedHopperOpen:S.AppliedReceiverOpen;
 return Open?TEXT("열림"):TEXT("닫힘");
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
 const FString WH=Quantity(B.WeighingCount,B.WeighingCount*S.SourceKg(I));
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
   const double Remaining=A.BatchMode==EProcessBatchMode::Full?M.Source*S.SourceKg(I):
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
