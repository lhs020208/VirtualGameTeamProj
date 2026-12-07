#include "ProcessControlService.h"
#include "ProcessDisplay.h"
#include <cmath>

namespace {
bool Current(const FProcessControlMachine& M,double Now)
{
 const auto& S=M.Snapshot;
 return M.Connected&&S.Validity==EPlantValueValidity::Valid&&S.Error.IsEmpty()&&
        S.PublishedWallSeconds>0&&Now>=S.PublishedWallSeconds&&Now-S.PublishedWallSeconds<=2.;
}
}
FString UProcessControlService::ChargeComparison(int32 I,double Now) const
{
 const auto& S=State.Snapshot;
 const auto R=GetAppliedRecipe();
 const bool Fresh=Current(State,Now);
 const int32 Initial=Fresh&&S.InitialSupplierCounts.IsValidIndex(I)?S.InitialSupplierCounts[I]:INDEX_NONE;
 const int32 Stock=!Fresh?INDEX_NONE:S.EquipmentOnly?0:S.SupplyABatch.Valid&&S.SequentialBatch.Materials.IsValidIndex(I)?
                       S.SequentialBatch.Materials[I].SourceCount:INDEX_NONE;
 auto Count=[](int32 N){return N<0?FString(TEXT("미확인")):FString::Printf(TEXT("%d개"),N);};
 double Kg=0;
 bool Enabled=false,Full=false;
 if(R.Entries.Num()){
  for(const auto& E:R.Entries)if(E.Enabled&&E.Supplier==I){Enabled=true;Full=E.FullStock;Kg=E.TargetKg;break;}
 }else{
  Enabled=I==0||(R.Mode==EProcessBatchMode::SequentialAB&&(I==1||(I==2&&R.AdditiveEnabled)));
  Full=I==0&&R.Mode==EProcessBatchMode::Full;
  Kg=I==0?R.TargetAKg:I==1?R.TargetBKg:R.TargetCKg;
 }
 const double LoadedKg=Fresh?S.SourceKg(I):0;
 const double RecipeMm=R.DiameterMm.IsValidIndex(I)?R.DiameterMm[I]:0;
 const double Grain=RecipeMm>0?ProcessRecipe::GrainKg(RecipeMm):LoadedKg;
 FString Goal=TEXT("사용 안 함");
 if(Full)Goal=RecipeRevision==0?TEXT("기본 목표 · 전량"):TEXT("전량");
 else if(Enabled){
  const int32 N=R.TargetCounts.IsValidIndex(I)?R.TargetCounts[I]:0;
  Goal=N>0?Count(N)+TEXT(" · 약 ")+ProcessDisplay::Mass(Kg):Kg>0?ProcessDisplay::Mass(Kg):FString(TEXT("목표 미설정"));
  if(!N&&Grain>0&&Kg>0)Goal+=FString::Printf(TEXT(" (예상 약 %lld개)"),FMath::RoundToInt64(Kg/Grain));
 }
 FString Row=FString::Printf(TEXT("%c · 처음 담을 양 %s · 현재 재고 %s · 이번 배치에서 보낼 양 %s"),'A'+I,*Count(Initial),*Count(Stock),*Goal);
 if(LoadedKg>0)Row+=TEXT(" · 장입 지름 ")+ProcessDisplay::Number(2000.*std::cbrt(LoadedKg/(1200.*4.*UE_DOUBLE_PI/3.)))+TEXT(" mm");
 if(RecipeMm>0&&(LoadedKg<=0||FMath::Abs(LoadedKg-Grain)>1e-13))
  Row+=TEXT(" · ")+ProcessDisplay::Number(RecipeMm)+TEXT(" mm 레시피 · 호퍼별 장입 지름으로 목표 환산 필요");
 return Row;
}

void UProcessControlService::InvalidateScale(){ScaleStage=EScaleStage::Idle;ScaleLease.Reset();}

FString UProcessControlService::ScaleBlock(double Now) const
{
 const auto& S=State.Snapshot;
 if(!Current(State,Now)||S.WeighingMass.Validity!=EPlantValueValidity::Valid||!FMath::IsFinite(S.WeighingMass.Kg)||S.InWeighingHopper<0)
  return TEXT("WH-101 최신 입자 수·질량 확인 대기");
 if(AutoRun.State.Active||AutoRun.State.RecoveryPending||State.AutomationActive||State.IsStopping())return TEXT("배치 또는 정지 처리 중 · 새 배치 준비 시 확인하세요.");
 if(S.InWeighingHopper>0)return FString::Printf(TEXT("WH-101 입자 %d개 남음 · 호퍼를 비운 뒤 확인하세요."),S.InWeighingHopper);
 if(S.WeighingMass.Kg!=0)return TEXT("WH-101 원료 질량이 0 g이 아닙니다.");
 if(ScaleStage!=EScaleStage::Idle&&(ScaleConnection!=State.Connection||ScaleEpoch!=S.Epoch||ScaleLease!=(WebOwnsControl()?WebLeaseId:FString())))
  return TEXT("연결·세대 또는 조작 주체 변경 · 처음부터 확인하세요.");
 return FString();
}
FString UProcessControlService::ScaleNext() const
{
 switch(ScaleStage){
 case EScaleStage::ZeroChecked:return TEXT("scale_load");
 case EScaleStage::Loaded:return TEXT("scale_remove");
 case EScaleStage::Removed:return TEXT("scale_finish");
 default:return TEXT("scale_zero");
 }
}
FString UProcessControlService::ScaleStatus(double Now) const
{
 const FString Why=ScaleBlock(Now);
 if(!Why.IsEmpty())return Why;
 const double LoadKg=ScaleStage==EScaleStage::Loaded?.1:0.;
 const FString Reading=TEXT("시험 표시값 ")+ProcessDisplay::Mass(State.Snapshot.WeighingMass.Kg+LoadKg);
 switch(ScaleStage){
 case EScaleStage::ZeroChecked:return TEXT("빈 호퍼 0 g 확인 · ")+Reading+TEXT(" · 다음 단계는 가상 추 100 g 확인입니다.");
 case EScaleStage::Loaded:return TEXT("가상 기준 하중 100 g · ")+Reading+TEXT(" · 비교 후 추를 제거하세요.");
 case EScaleStage::Removed:return TEXT("추 제거 · ")+Reading+TEXT(" · 0 g 복귀를 확인하세요.");
 case EScaleStage::Complete:return TEXT("모델 계량 확인 완료 · ")+Reading;
 default:return TEXT("빈 호퍼 0 g 확인 전 · ")+Reading;
 }
}
FString UProcessControlService::ScaleActionReason(const FString& Action,double Now) const
{
 if(Action==TEXT("scale_cancel"))return ScaleStage==EScaleStage::Idle?FString(TEXT("진행 중인 확인 없음")):FString();
 const FString Why=ScaleBlock(Now);
 if(!Why.IsEmpty())return Why;
 return Action==ScaleNext()?FString():FString(TEXT("현재 확인 단계가 달라졌습니다."));
}
bool UProcessControlService::StepScale(const FString& Action,FString& Reason)
{
 if(WebOwnsControl()&&!WebDispatch){Reason=LocalOperatorReason();return false;}
 const double Now=FPlatformTime::Seconds();
 Reason=ScaleActionReason(Action,Now);
 if(!Reason.IsEmpty())return false;
 if(Action==TEXT("scale_cancel")){InvalidateScale();Reason=TEXT("계량 확인 취소");return true;}
 if(Action==TEXT("scale_zero")){
  ScaleEpoch=State.Snapshot.Epoch;ScaleConnection=State.Connection;ScaleLease=WebOwnsControl()?WebLeaseId:FString();
  ScaleStage=EScaleStage::ZeroChecked;
 }else if(Action==TEXT("scale_load"))ScaleStage=EScaleStage::Loaded;
 else if(Action==TEXT("scale_remove"))ScaleStage=EScaleStage::Removed;
 else ScaleStage=EScaleStage::Complete;
 Reason=ScaleStatus(Now);return true;
}
