#include "ProcessAutoRun.h"
#include "ProcessPlantBinding.h"

namespace {
FVector Boundary(const FPlantSimulationSnapshot& S,int32 Supplier,bool Applied)
{
 FVector Pa=Applied?S.AppliedGaugePressurePa:S.RequestedGaugePressurePa;
 Pa.X=S.SupplierPressure(Supplier,Applied);
 return Pa;
}
}
const FProcessCommandRecord* FProcessAutoRun::LatestStagePressure(const FProcessControlMachine& M,const FString& Equipment) const
{
 if(!State.Active||!State.PressureStageToken.IsValid())return nullptr;
 const FProcessCommandRecord* Latest=nullptr;
 for(const auto& Pair:M.History){
  const auto& R=Pair.Value;
  if(R.PressureStage==State.PressureStageToken&&R.PressureBatch==State.RunId&&R.EquipmentId==Equipment&&
     R.Epoch==State.Epoch&&R.Connection==M.Connection&&R.Revision>0&&(!Latest||R.Revision>Latest->Revision))Latest=&R;
 }
 return Latest;
}
bool FProcessAutoRun::FeedPressureStage(EProcessAutoStage Stage)
{
 return Stage==EProcessAutoStage::OpenFeedInlet||Stage==EProcessAutoStage::OpenA||Stage==EProcessAutoStage::Feeding;
}
bool FProcessAutoRun::TransferPressureStage(EProcessAutoStage Stage)
{
 return Stage==EProcessAutoStage::OpenWeigher||Stage==EProcessAutoStage::Transferring;
}
bool FProcessAutoRun::PressureParticipant(const FString& Id) const
{
 if(FeedPressureStage(State.Stage))return Id==TEXT("weigher")||Id==ProcessPlantBinding::SupplierId(State.ActiveSupplier);
 return TransferPressureStage(State.Stage)&&(Id==TEXT("weigher")||(State.Stage==EProcessAutoStage::Transferring&&Id==TEXT("receiver")));
}
int64 FProcessAutoRun::PressureTransferId(const FPlantSimulationSnapshot& S) const
{
 // The worker captures the cohort on the opening edge, before the VT end switch.
 if(State.Stage==EProcessAutoStage::OpenWeigher)return S.RequestedHopperOpen&&S.AppliedHopperOpen?S.Transfer.Id:0;
 return State.Stage==EProcessAutoStage::Transferring?State.TransferId:0;
}
FVector FProcessAutoRun::StageBaseline() const
{
 return FeedPressureStage(State.Stage)?State.FeedBaseline():State.LockedTransferPressurePa;
}
FString FProcessAutoRun::PressureSection() const
{
 if(State.Active&&State.Stage==EProcessAutoStage::OpenFeedInlet)return FString::Printf(TEXT("공급 %c → WH-101 · V102%c 입구 개방"),'A'+State.ActiveSupplier,'A'+State.ActiveSupplier);
 if(State.Active&&State.Stage==EProcessAutoStage::OpenA)return FString::Printf(TEXT("공급 %c → WH-101 · V101%c 출구 개방"),'A'+State.ActiveSupplier,'A'+State.ActiveSupplier);
 if(State.Active&&State.Stage==EProcessAutoStage::OpenWeigher)return TEXT("WH-101 → RH-201 · VT 출구 개방");
 if(State.Active&&State.Stage==EProcessAutoStage::Feeding)return FString::Printf(TEXT("%c 공급 → 칭량 중"),'A'+State.ActiveSupplier);
 if(State.Active&&State.Stage==EProcessAutoStage::Transferring)return TEXT("칭량 → 수취 이송 중");
 return StageText(State.Stage);
}
bool FProcessAutoRun::PressureFlow(const FPlantSimulationSnapshot& S,double& Flow) const
{
 if(!State.Active||State.Epoch!=S.Epoch)return false;
 if(FeedPressureStage(State.Stage)&&S.SupplyValvePressures.IsValidIndex(State.ActiveSupplier)){
  const auto& Valve=S.SupplyValvePressures[State.ActiveSupplier];
  if(Valve.Supplier==State.ActiveSupplier&&Valve.FlowValid&&FMath::IsFinite(Valve.FlowM3s)){Flow=Valve.FlowM3s;return true;}
 }
 if(TransferPressureStage(State.Stage)&&PressureTransferId(S)>0&&PressureTransferId(S)==S.Transfer.Id&&S.Transfer.Validity==EPlantValueValidity::Valid&&
    S.AppliedHopperOpen&&!S.AppliedReceiverOpen&&S.Transfer.CarrierFlowValid){Flow=S.Transfer.CalculatedCarrierFlowM3s;return true;}
 return false;
}
FString FProcessAutoRun::PressureUnavailable(const FProcessControlMachine& M,double Now,const FString& Equipment,bool CheckPending) const
{
 const auto& S=M.Snapshot;
 if(M.IsStopping())return TEXT("전체 정지 확인 중 · 압력은 자동으로 대기압으로 복귀합니다.");
 if(M.StopStage==EProcessStopStage::Failed)return TEXT("전체 정지 실패 · 장비 상태 확인 후 정지를 다시 요청하세요.");
 const bool Feed=FeedPressureStage(State.Stage);
 if(!State.Active||(!Feed&&!TransferPressureStage(State.Stage)))return StageText(State.Stage)+TEXT(" · 공급 또는 칭량→수취 이송 중에만 조절 가능합니다.");
 if(!M.Connected||State.Connection!=M.Connection||State.Epoch!=S.Epoch||S.Validity!=EPlantValueValidity::Valid||!S.Error.IsEmpty()||
    Now<S.PublishedWallSeconds||Now-S.PublishedWallSeconds>2.||!S.AppliedPressureValid)return TEXT("최신 작업자 압력과 유로 상태 확인 중");
 if(!S.PressureControlEnabled)return TEXT("이 해석 구성은 호퍼 압력 제어를 지원하지 않습니다.");
 if(State.BatchRevision>0&&(!S.SupplyABatch.Valid||S.SupplyABatch.CaptureRevision!=State.BatchRevision||
    S.SequentialBatch.ActiveSupplier!=State.ActiveSupplier))return TEXT("이번 계량분과 공급원 확인 중 · 최신 응답을 기다리세요.");
 if(!M.ManualGranted)return TEXT("운전 권한 미확인 · 정지 상태를 확인하세요.");
 if(S.Execution!=EPlantExecutionState::Running||!S.RequestedRunning)return TEXT("계산 실행 확인 중");
 if(S.AppliedReceiverOpen||S.RequestedReceiverOpen)return TEXT("수취 출구 실제 닫힘 확인 중");
 if(AnyPlantPurge(S,[](const auto& P){return P.Supported&&(!P.Valid||P.AppliedEnabled||P.RequestedEnabled||P.FlowM3s!=0||P.RequestedGaugePa!=0||P.AppliedGaugePa!=0);}))return TEXT("연결부 공기 차단 확인 중");
 if(State.ActiveSupplier<0||State.ActiveSupplier>=6)return TEXT("현재 공급원 확인 중");
 if(S.ValveActuators.ContainsByPredicate([](const auto& V){return V.Tripped;}))return TEXT("밸브 과부하 · 전체 정지 후 장비 상태를 확인하세요.");
 const bool InletStroke=State.Stage==EProcessAutoStage::OpenFeedInlet;
 const bool Opening=InletStroke||State.Stage==EProcessAutoStage::OpenA||State.Stage==EProcessAutoStage::OpenWeigher;
 if(Feed&&S.DoseCutoff.Triggered&&S.DoseCutoff.BatchRevision==State.BatchRevision&&S.DoseCutoff.Supplier==State.ActiveSupplier)
  return TEXT("작업자 목표량 차단 · 게이트 닫힘 확인 중");
 if(Opening){
  const FString Valve=InletStroke?ProcessPlantBinding::InletId(State.ActiveSupplier):
      Feed?FString(ProcessPlantBinding::SupplierId(State.ActiveSupplier)):FString(TEXT("weigher"));
  const auto* Open=M.History.Find(State.PendingRequest);
  const int32 Drive=InletStroke?S.RequestedSuppliers.Num()+2+State.ActiveSupplier:Feed?State.ActiveSupplier:S.RequestedSuppliers.Num();
  if(!Open||Open->Command!=EProcessCommand::Valve||Open->EquipmentId!=Valve||Open->Value!=1||
     (!Open->IsPending()&&Open->Status!=EProcessCommandStatus::Applied)||Open->Connection!=M.Connection||Open->Epoch!=S.Epoch||
     Open->Revision<=0||S.ProcessedControlRevision<Open->Revision||S.Sequence<=Open->BaselineSequence||
     !S.ValveActuators.IsValidIndex(Drive))return TEXT("이번 자동 열기 요청의 작업자 응답을 기다리세요.");
  const auto& V=S.ValveActuators[Drive];
  if(V.Tripped)return TEXT("밸브 과부하 · 전체 정지 후 장비 상태를 확인하세요.");
  if(V.Closed||!FMath::IsFinite(V.AngleDegrees)||V.AngleDegrees<=0||!FMath::IsFinite(V.AngularSpeedDegrees)||V.AngularSpeedDegrees<0||
     (S.ClosureGuardMask&(1u<<Drive)))return TEXT("밸브 열림 진행 확인 중 · 실제 위치를 확인하세요.");
  if(!Feed&&S.Transfer.OpeningControlRevision!=Open->Revision&&
     !(State.RecoveryCount>0&&State.TransferId>0&&S.Transfer.Id==State.TransferId))return TEXT("이번 VT 열기 요청의 이송 기준 확인 중");
 }
 if(Feed){
  if(Equipment!=TEXT("weigher")&&Equipment!=ProcessPlantBinding::SupplierId(State.ActiveSupplier))return PressureSection()+TEXT(" · 현재 공급원과 칭량호퍼만 조절 가능합니다.");
  if(InletStroke){
   if(!S.HasInlet(State.ActiveSupplier)||!(S.RequestedInlets&(1u<<State.ActiveSupplier))||
      S.AppliedSupplierMask||S.RequestedSuppliers.Contains(true)||S.RequestedHopperOpen||S.AppliedHopperOpen||
      !S.ValveActuators.IsValidIndex(State.ActiveSupplier)||!S.ValveActuators[State.ActiveSupplier].Closed||S.ValveActuators[State.ActiveSupplier].Tripped)
    return TEXT("WH-101 입구 개방 중 · 공급 출구 실제 닫힘과 단독 유로를 확인하세요.");
  }else if(S.InletCount&&!S.IsInletOpen(State.ActiveSupplier))return TEXT("선택 공급 경로의 WH-101 입구 열림 확인 후 압력을 적용하세요.");
  if(!InletStroke&&(!S.RequestedSuppliers.IsValidIndex(State.ActiveSupplier)||!S.RequestedSuppliers[State.ActiveSupplier]||
     S.AppliedSupplierMask!=(1<<State.ActiveSupplier)||S.RequestedHopperOpen||S.AppliedHopperOpen||
     (State.UsesFullStock(State.ActiveSupplier)&&S.SupplyABatch.SourceCount==0)||
     (S.DoseCutoff.Supported&&!State.UsesFullStock(State.ActiveSupplier)&&(!S.DoseCutoff.Armed||S.DoseCutoff.Triggered||S.DoseCutoff.Cancelled))))
   return TEXT("공급 종료 또는 게이트 보호 닫힘 · 다음 공급·이송 구간을 기다리세요.");
 }else{
  if(Opening&&Equipment==TEXT("receiver"))return TEXT("VT 열림 끝 위치 확인 후 수취 압력을 적용하세요.");
  if(Equipment!=TEXT("weigher")&&Equipment!=TEXT("receiver"))return TEXT("칭량→수취 이송 · 칭량·수취 압력만 조절 가능합니다.");
  if(S.InletCount==7&&!S.IsInletOpen(6))return TEXT("RH-201 입구 BV122 열림 확인 후 압력을 적용하세요.");
  if(PressureTransferId(S)<=0||S.Transfer.Id!=PressureTransferId(S)||S.Transfer.Validity!=EPlantValueValidity::Valid||
     S.Transfer.State==EPlantTransferState::Complete||S.Transfer.State==EPlantTransferState::Indeterminate||S.Transfer.AdditionalInflowCount)
   return TEXT("이송 완료 또는 이송 기준 미확인");
  if(!S.AppliedHopperOpen||!S.RequestedHopperOpen||S.AppliedSupplierMask)return TEXT("칭량 출구 열림과 공급 밸브 닫힘 확인 중");
  for(bool Open:S.RequestedSuppliers)if(Open)return TEXT("공급 밸브 닫힘 요청 확인 중");
  if(State.BatchMode!=EProcessBatchMode::Full&&!S.SupplyABatch.DoseFinalized)return TEXT("작업자 최종 계량 확정 확인 중");
 }
 if(State.ReceiverPressurePending)return CheckPending?FString(TEXT("적용 확인 중 · 작업자 응답을 기다리세요.")):FString();
 const FVector Expected=State.PressureStageToken.IsValid()?State.ExpectedPressurePa:StageBaseline();
 if(Boundary(S,State.ActiveSupplier,true)!=Expected)return TEXT("단계 압력 적용 확인 중");
 return FString();
}
FString FProcessAutoRun::ReceiverPressureUnavailable(const FProcessControlMachine& M,double Now) const
{
 return PressureUnavailable(M,Now,TEXT("receiver"));
}
FProcessCommandRecord FProcessAutoRun::RequestReceiverPressure(FGuid Id,int64 Epoch,int64 TransferId,double Pa,FProcessControlMachine& M,double Now,const FProcessControlTransport& Send)
{
 return RequestStagePressure(Id,Epoch,TransferId,Pa,M,Now,Send,TEXT("receiver"));
}
FProcessCommandRecord FProcessAutoRun::RequestStagePressure(FGuid Id,int64 Epoch,int64 TransferId,double Pa,FProcessControlMachine& M,double Now,const FProcessControlTransport& Send,const FString& Equipment)
{
 if(M.History.Contains(Id))return M.Submit(Id,Epoch,Equipment,EProcessCommand::Pressure,Pa,Now,Send);
 FString Why=PressureUnavailable(M,Now,Equipment);
 if(State.ReceiverPressurePending&&PressureUnavailable(M,Now,Equipment,false).IsEmpty()&&
    State.PressureEquipment==Equipment&&State.ReceiverPressureRequestedPa==Pa&&Epoch==State.Epoch&&TransferId==State.ReceiverPressureTransferId){
  if(const auto* Prior=M.History.Find(State.ReceiverPressureRequest))return *Prior;
 }
 if(TransferId!=PressureTransferId(M.Snapshot)||Epoch!=State.Epoch)Why=TEXT("이송 또는 초기화 세대 변경");
 const int32 Axis=PlantControl::PressureTarget(Equipment);
 if(Axis==INDEX_NONE||!FMath::IsFinite(Pa)||Pa < -1000||Pa>(Axis==2?0:1000))Why=TEXT("잘못된 압력 대상 또는 모델 범위 밖 입력");
 TGuardValue<bool> Dispatch(M.AutomationDispatch,true);
 TGuardValue<FGuid> Concurrent(M.ConcurrentPressureOpening,State.PendingRequest);
 TGuardValue<bool> WorkerAck(M.StagePressureDispatch,true);
 const auto R=M.Submit(Id,Epoch,Equipment,EProcessCommand::Pressure,Pa,Now,Send,Why);
 if(auto* Record=M.History.Find(Id)){
  Record->PressureStage=State.PressureStageToken;Record->PressureBatch=State.RunId;
  Record->PressureSupplier=State.ActiveSupplier;Record->PressureTransfer=TransferId;
 }
 if(!R.IsPending()&&R.Status!=EProcessCommandStatus::Applied)return R;
 if(!State.PressureStageToken.IsValid())State.ExpectedPressurePa=StageBaseline();
 State.PressureEquipment=Equipment;
 State.ReceiverPressureRequest=R.RequestId;State.ReceiverPressureTransferId=TransferId;State.ReceiverPressureRevision=R.Revision;
 State.ReceiverPressurePreviousPa=Boundary(M.Snapshot,State.ActiveSupplier,true)[Axis];State.ReceiverPressureRequestedPa=Pa;
 State.ReceiverPressureRequestedSeconds=M.Snapshot.PhysicalSeconds;State.ReceiverPressurePending=R.IsPending();
 State.ReceiverPressureAppliedSeconds=R.IsPending()?-1:M.Snapshot.PhysicalSeconds;
 State.ReceiverPressureStatus=R.IsPending()?TEXT("적용 확인 중"):TEXT("적용 완료 · 작업자 설정 일치");
 if(!R.IsPending()){State.ReceiverPressureConfirmedPa=Pa;State.ExpectedPressurePa[Axis]=Pa;}
 return R;
}
bool FProcessAutoRun::ObserveReceiverPressure(FProcessControlMachine& M,FString& Why)
{
 const auto& S=M.Snapshot;
 const FVector Actual=Boundary(S,State.ActiveSupplier,true);
 if(!State.ReceiverPressurePending)return Actual==(State.PressureStageToken.IsValid()||State.ReceiverPressureRequest.IsValid()?State.ExpectedPressurePa:StageBaseline());
 const auto* R=M.History.Find(State.ReceiverPressureRequest);
 if(!R||R->Epoch!=State.Epoch||R->Connection!=State.Connection){Why=TEXT("압력 요청 세대·연결 불일치");return false;}
 const int32 Axis=PlantControl::PressureTarget(R->EquipmentId);
 FVector Next=State.ExpectedPressurePa;Next[Axis]=R->Value;
 if(R->Status==EProcessCommandStatus::Applied&&S.Sequence>R->BaselineSequence&&S.PressureAppliedRevision>=R->Revision&&Actual==Next&&Boundary(S,State.ActiveSupplier,false)[Axis]==R->Value){
  State.ExpectedPressurePa=Next;State.ReceiverPressureConfirmedPa=R->Value;State.ReceiverPressurePending=false;
  State.ReceiverPressureAppliedSeconds=S.PressureAppliedSimulationSeconds;State.ReceiverPressureStatus=TEXT("적용 완료 · 작업자 압력 설정 확인");
  return true;
 }
 if(State.Stage==EProcessAutoStage::Transferring&&S.Transfer.State==EPlantTransferState::Complete)return Actual==State.ExpectedPressurePa||Actual==Next;
 if(R->Status==EProcessCommandStatus::Rejected&&Actual==State.ExpectedPressurePa){
  State.ReceiverPressurePending=false;State.ReceiverPressureStatus=R->Message;return true;
 }
 if(!R->IsPending()){Why=State.ReceiverPressureStatus=TEXT("압력 적용 실패 · ")+R->Message;return false;}
 return Actual==State.ExpectedPressurePa||(Actual==Next&&S.PressureAppliedRevision>=R->Revision);
}
void FProcessAutoRun::EndReceiverPressure()
{
 if(State.ReceiverPressurePending)State.ReceiverPressureStatus=TEXT("취소 · 단계 종료 또는 전체 정지");
 State.ReceiverPressurePending=false;
}
