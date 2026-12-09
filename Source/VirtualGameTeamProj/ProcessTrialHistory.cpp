#include "ProcessTrialHistory.h"
#include "ProcessDisplay.h"
#include "ProcessPlantBinding.h"
#include "ProcessControlTypes.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"

namespace ProcessTrialPresentation {
FString N(double V){return ProcessDisplay::Number(V);}
FString At(double V){return N(V)+TEXT(" 해석초");}
FString Count(int32 V){return V>=0?LexToString(V)+TEXT("개"):FString(TEXT("미확인"));}
FString Quantity(int32 C,double Kg){return C<0?FString(TEXT("미확인")):Count(C)+TEXT(" / ")+ProcessDisplay::Mass(Kg);}
FString Signed(double V){return (V>0?FString(TEXT("+")):FString())+N(V);}
FString File(const FString& Key,int I,const FString& Mode){
 return FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("ProcessTrialComparisons"),Key,FString::Printf(TEXT("%c-%s.json"),'A'+I,*Mode));
}
bool Store(const FString& Key,int I,const FProcessTrialHistory& H,const TArray<FString>& Rows,int64 Capture,double Decision){
 auto J=MakeShared<FJsonObject>();J->SetStringField(TEXT("conditions"),Key);J->SetStringField(TEXT("mode"),H.Mode);
 J->SetStringField(TEXT("batch"),H.Batch.ToString());J->SetStringField(TEXT("epoch"),LexToString(H.Epoch));
 J->SetNumberField(TEXT("supplier"),I);J->SetStringField(TEXT("capture"),LexToString(Capture));J->SetNumberField(TEXT("decision_s"),Decision);
 TArray<TSharedPtr<FJsonValue>> Values;for(const auto& R:Rows)Values.Add(MakeShared<FJsonValueString>(R));J->SetArrayField(TEXT("rows"),Values);
 FString Json;if(!FJsonSerializer::Serialize(J,TJsonWriterFactory<>::Create(&Json)))return false;
 const FString Latest=File(Key,I,H.Mode);
 const FString Record=FPaths::Combine(FPaths::GetPath(Latest),H.Batch.ToString(),
  FString::Printf(TEXT("%c-%lld-%s.json"),TCHAR('A'+I),Capture,*H.Mode));
 auto& FM=IFileManager::Get();
 auto Write=[&](const FString& Dest){
  FM.MakeDirectory(*FPaths::GetPath(Dest),true);
  const FString Tmp=Dest+TEXT(".")+FGuid::NewGuid().ToString()+TEXT(".tmp");
  if(FFileHelper::SaveStringToFile(Json,*Tmp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)&&FM.Move(*Dest,*Tmp,true))return true;
  FM.Delete(*Tmp);return false;
 };
 return Write(Record)&&(H.Mode!=TEXT("normal")||Write(Latest));
}
bool ReadNormal(const FString& Key,int I,TArray<FString>& Rows,FString& Id){
 FString Text;if(!FFileHelper::LoadFileToString(Text,*File(Key,I,TEXT("normal"))))return false;
 TSharedPtr<FJsonObject> J;FString Mode,Conditions;double Source=-1;
 return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),J)&&J&&J->TryGetStringField(TEXT("mode"),Mode)&&Mode==TEXT("normal")&&
  J->TryGetStringField(TEXT("conditions"),Conditions)&&Conditions==Key&&J->TryGetNumberField(TEXT("supplier"),Source)&&Source==I&&
  J->TryGetStringField(TEXT("batch"),Id)&&J->TryGetStringArrayField(TEXT("rows"),Rows)&&Rows.Num()==FProcessTrialHistory::RowLabels().Num();
}
}
const TArray<FString>& FProcessTrialHistory::RowLabels(){
 static const TArray<FString> Labels={TEXT("계량 목표"),TEXT("WH-101 누적 도착"),TEXT("WH-101 잔량"),TEXT("계량 편차 · 해당 원료 잔량 − 목표"),TEXT("계량 판정"),TEXT("시작부터 판정·중단까지")};return Labels;
}
void FProcessTrialHistory::Begin(const FProcessRecipe& Recipe,const FProcessAutoSnapshot& Run,const FPlantSimulationSnapshot& S,EPlantForeignCharge Charge){
 using namespace ProcessTrialPresentation;
 *this=FProcessTrialHistory();Batch=Run.RunId;Epoch=Run.Epoch;Mode=Run.ExecutionMode;Config=Recipe.Exception;
 if(Mode==TEXT("exception"))ForeignTrial=ProcessRecipe::ForeignChargeDescription(Charge);
 StartRevision=S.RequestedControlRevision;
 for(const auto& M:S.SequentialBatch.Materials)Stock.Add(M.SourceCount);
 if(S.Validity!=EPlantValueValidity::Valid||S.PhysicalSeconds!=0||!S.InitialParticleLayout.Len()||S.InitialSupplierCounts.Num()!=6||Stock.Num()!=6||S.SupplierDiametersMm.Num()!=6){
  ComparisonBlock=TEXT("시작 시점의 입자 배치·속도 또는 장입 개수·지름 미확인");return;
 }
 auto Ordinary=Recipe;Ordinary.Name.Reset();Ordinary.Exception={};
 const FString Model=ProcessPlantBinding::IsLowPoly(S.SourceActorPath)?FString(ProcessPlantBinding::LowPolyMap):S.SourceActorPath;
 FString Key=TEXT("trial-v1|")+Model+TEXT("|")+ProcessRecipe::Encode(Ordinary)+TEXT("|")+S.InitialParticleLayout;
 if(!S.AppliedPressureValid||!S.AppliedRPMValid||S.ValveActuators.Num()!=S.ExpectedValveCount()){
  ComparisonBlock=TEXT("배치 시작 시 적용 압력·회전수 또는 밸브 위치 미확인");return;
 }
 for(const auto& V:S.ValveActuators)
  Key+=FString::Printf(TEXT("|v%.17g/%.17g/%d/%d/%d"),V.AngleDegrees,V.AngularSpeedDegrees,V.Open,V.Closed,V.Tripped);
 for(int I=0;I<6;++I)Key+=FString::Printf(TEXT("|p%.17g"),S.SupplierPressure(I,true));
 Key+=FString::Printf(TEXT("|wh%.17g/rh%.17g/rpm%.17g"),S.AppliedGaugePressurePa.Y,S.AppliedGaugePressurePa.Z,S.AppliedRPM);
 // Preserve the input precision even when table values are shortened for display.
 for(int I=0;I<6;++I)Key+=FString::Printf(TEXT("|%d/%d/%.17g"),S.InitialSupplierCounts[I],Stock[I],S.SupplierDiametersMm[I]);
 FTCHARToUTF8 Utf(*Key);FSHA1 Hash;Hash.Update(reinterpret_cast<const uint8*>(Utf.Get()),Utf.Length());Hash.Final();
 uint8 Digest[20];Hash.GetHash(Digest);ComparisonKey=BytesToHex(Digest,20);
}
void FProcessTrialHistory::Observe(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A){
 using namespace ProcessTrialPresentation;
 if(!Batch.IsValid()||Batch!=A.RunId||Epoch!=S.Epoch||A.Epoch!=Epoch||S.Sequence<Sequence||S.Validity!=EPlantValueValidity::Valid)return;
 Sequence=S.Sequence;Seconds=S.PhysicalSeconds;
 const bool Trial=Mode==TEXT("exception");Supplier=Trial&&!Config.Kind.IsEmpty()?Config.Supplier:A.ActiveSupplier;
 if(Supplier<0||Supplier>=6)return;
 Equipment=Trial&&Config.Kind==TEXT("vt_open")?FString(TEXT("weigher")):FString(ProcessPlantBinding::SupplierId(Supplier));
 const FString Source=FString::Chr(TCHAR('A'+Supplier));
 const auto& Event=S.ExceptionTest;const bool EventOK=Trial&&!Config.Kind.IsEmpty()&&Event.BatchId==Batch&&Event.Epoch==Epoch&&Event.RecipeRevision==A.ExecutionRecipeRevision;
 const auto GetReport=[&](int I)->const FPlantWeighingReport*{
  if(!S.SequentialBatch.Materials.IsValidIndex(I))return nullptr;
  const auto& R=S.SequentialBatch.Materials[I].Weighing;
  return R.Capture>StartRevision?&R:nullptr;
 };
 const auto* R=GetReport(Supplier);
 if(R&&EventOK&&Event.Capture&&R->Capture!=Event.Capture)R=nullptr;
 Capture=R?R->Capture:EventOK?Event.Capture:0;
 const bool Cancelled=EventOK&&Event.Status==TEXT("cancelled");
 const bool Interrupted=!A.Active&&(A.RecoveryPending||A.RecoveryAbandoned||A.Stage==EProcessAutoStage::Cancelled||A.Stage==EProcessAutoStage::Failed);
 const double Stop=Interrupted?(A.StopConfirmedSeconds>=0?A.StopConfirmedSeconds:Cancelled?Event.EndSeconds:A.StopRequestedSeconds):-1;
 auto MakeRows=[&](int I,const FPlantWeighingReport* W){
  const bool Full=A.UsesFullStock(I);
  const int Target=Full?(Stock.IsValidIndex(I)?Stock[I]:INDEX_NONE):(A.LockedTargetCounts.IsValidIndex(I)?A.LockedTargetCounts[I]:0);
  const double Kg=A.DoseFor(I,false);
  const bool ByCount=Full||Target>0;
  const FString Goal=ByCount?(Full?FString(TEXT("전량 · ")):FString())+Count(Target):ProcessDisplay::Mass(Kg)+TEXT(" ± ")+ProcessDisplay::Mass(A.DoseFor(I,true));
  const FString Unknown=TEXT("미확인");
  const int Arr=W?W->EverArrived:INDEX_NONE;
  const bool Confirmed=W&&W->DecisionSeconds>=0&&!W->Rejected;
  const double Decision=W&&W->DecisionSeconds>=0?W->DecisionSeconds:Stop;
  FString Verdict=Confirmed?(Full?TEXT("전량 확인 · 계량 확정"):ByCount?TEXT("목표 개수 충족 · 계량 확정"):TEXT("허용 범위 내 · 계량 확정")):W&&W->Rejected?TEXT("계량 확정 거부"):Cancelled?TEXT("시험 취소 · 계량 미확정"):Interrupted?TEXT("운전 중단 · 계량 미확정"):TEXT("계량 미확정");
  if(Confirmed&&(ByCount?W->ArrivedCount!=Target:FMath::Abs(W->ArrivedKg-Kg)>A.DoseFor(I,true)+1e-12))
   Verdict=TEXT("허용 범위 밖 · 실측량으로 계량 확정");
  if(W&&!W->DecisionReason.IsEmpty()&&!Confirmed)Verdict+=TEXT(" · ")+W->DecisionReason;
  if(!Confirmed&&!(W&&W->Rejected)&&!Cancelled&&!Interrupted&&W&&W->AwaitingStability)Verdict=TEXT("칭량 안정 대기");
  if(!Confirmed&&!(W&&W->Rejected)&&!A.Active&&!A.Reason.IsEmpty())Verdict+=TEXT(" · ")+A.Reason;
  const FString Difference=!W||W->ArrivedCount<0||(ByCount&&Target<0)?Unknown:ByCount?Signed(W->ArrivedCount-Target)+TEXT("개"):Signed((W->ArrivedKg-Kg)*1000.)+TEXT(" g");
  return TArray<FString>{Goal,Quantity(Arr,W?W->EverKg:0),Quantity(W?W->HopperParticles:INDEX_NONE,W?W->HopperKg:0),Difference,Verdict,
   Decision>=A.StartedSimulationSeconds&&Decision>=0?At(Decision-A.StartedSimulationSeconds):FString(TEXT("관측 대기"))};
 };
 Result=MakeRows(Supplier,R);
 if(A.RecoveryPending&&A.StopConfirmedSeconds>=0&&A.StopConfirmedSeconds!=LastStop){
  LastStop=A.StopConfirmedSeconds;
  // Only attach quantities if the worker report is from this stop, even when the UI tick was late.
  FString Status=TEXT("전체 정지 확인 · 공급 ")+Source;
  if(R&&R->Seconds==LastStop)Status+=TEXT(" · 누적 도착 ")+Result[1]+TEXT(" · WH-101 잔량 ")+Result[2];
  else Status+=TEXT(" · 정지 시점 입자 집계 미확인");
  RecoveryEvents.Emplace(LastStop,Status);
 }
 if(A.RecoveryCount>0&&A.RecoverySeconds>=0&&A.RecoverySeconds!=LastResume){
  LastResume=A.RecoverySeconds;RecoveryEvents.Emplace(LastResume,TEXT("명시적 배치 재개"));
 }
 for(int I=0;!ComparisonKey.IsEmpty()&&I<6;++I){
  const auto* W=GetReport(I);if(!W||!A.UsesSupplier(I)||(Trial&&I!=Supplier))continue;
  const double End=W->DecisionSeconds>=0?W->DecisionSeconds:I==A.ActiveSupplier&&Interrupted?A.StopConfirmedSeconds:-1;
  if(End<0)continue;
  const FString Token=FString::Printf(TEXT("%d/%lld/%d/%d/%.17g"),I,W->Capture,W->Rejected,W->DecisionSeconds>=0,End);
  if(!Archived.Contains(Token)){
   Archived.Add(Token);
   if(!Store(ComparisonKey,I,*this,MakeRows(I,W),W->Capture,End))
    UE_LOG(LogTemp,Warning,TEXT("계량 비교 기록 저장 실패 · 배치 %s 공급 %d"),*Batch.ToString(),I);
  }
 }
 if(Trial&&ComparedSupplier!=Supplier){
  ComparedSupplier=Supplier;Normal.Reset();FString Id;
  if(!ComparisonKey.IsEmpty()&&ReadNormal(ComparisonKey,Supplier,Normal,Id))ComparisonNote=TEXT("같은 시작 조건 · 정상 실행 ")+Id;
  else{Normal.Reset();ComparisonNote=TEXT("같은 조건의 정상 실행 기록 없음");if(!ComparisonBlock.IsEmpty())ComparisonNote+=TEXT(" · ")+ComparisonBlock;}
 }
 const bool VT=Trial&&Config.Kind==TEXT("vt_open");
 const int Index=S.RequestedSuppliers.Num();
 const auto* Drive=S.ValveActuators.IsValidIndex(Index)?&S.ValveActuators[Index]:nullptr;
 const bool KnownPa=S.AppliedPressureValid&&S.AppliedSupplierPa.IsValidIndex(Supplier);
 const auto Gauge=[](double Pa){return Signed(Pa/1000.)+TEXT(" kPa(g)");};
 FString Position=TEXT("실제 위치 미확인");
 if(Drive){Position=Drive->Tripped?TEXT("과부하 정지"):Drive->Closed?TEXT("닫힘 확인"):Drive->Open?TEXT("열림 확인"):
  Drive->AngularSpeedDegrees<0?TEXT("닫는 중"):Drive->AngularSpeedDegrees>0?TEXT("여는 중"):TEXT("중간 위치");
  Position+=TEXT(" · ")+N(Drive->AngleDegrees)+TEXT("°");}
 const FString VTIntent=S.RequestedHopperOpen?TEXT("열림 요청"):TEXT("닫힘 요청");
 Details=Trial&&Config.Kind.IsEmpty()?ForeignTrial:Trial?ProcessRecipe::ExceptionPreview(Config):FString(TEXT("정상 실행 · 고장 예약 없음"));
 if(!ForeignTrial.IsEmpty()&&!Config.Kind.IsEmpty())Details+=TEXT("\n")+ForeignTrial;
 if(VT){
  Details+=TEXT("\nWH-101 출구 VT · ")+VTIntent+TEXT(" · ")+Position;
  Details+=TEXT("\n현재 WH-101 입자 질량 · ")+ProcessDisplay::Mass(S.WeighingMass.Kg,S.WeighingMass.Validity==EPlantValueValidity::Valid);
  if(R&&R->EverArrived>=0)Details+=TEXT("\n도착 이력이 있는 원료의 마지막 계량 관측 · ")+(R->DepartedLocations.IsEmpty()?FString(TEXT("호퍼 밖에서 관측된 입자 없음")):R->DepartedLocations);
 }else{
  const double Baseline=A.LockedSupplierFeedPa.IsValidIndex(Supplier)?A.LockedSupplierFeedPa[Supplier]:A.LockedFeedPressurePa.X;
  Details+=TEXT("\n공급 ")+Source+TEXT(" · 레시피 기준 ")+Gauge(Baseline)+TEXT(" · 유효 요청 ")+Gauge(S.SupplierPressure(Supplier,false))+TEXT(" · 실제 ")+(KnownPa?Gauge(S.SupplierPressure(Supplier,true)):FString(TEXT("미확인")));
  const auto* Flow=S.SupplyValvePressures.FindByPredicate([&](const auto& V){return V.Supplier==Supplier;});
  Details+=TEXT("\nWH-101 실제 ")+(KnownPa?Gauge(S.AppliedGaugePressurePa.Y):FString(TEXT("미확인")))+TEXT(" · 호퍼 사이 차압 ")+(KnownPa?Signed((S.SupplierPressure(Supplier,true)-S.AppliedGaugePressurePa.Y)/1000.)+TEXT(" kPa"):FString(TEXT("미확인")))+TEXT(" · 경로 유량 ")+(Flow&&Flow->FlowValid?N(Flow->FlowM3s)+TEXT(" m³/s"):FString(TEXT("미확인")));
 }
 const int Unique=R?R->EverArrived:INDEX_NONE;
 const bool Fired=EventOK&&Event.TriggerSeconds>=0,Changed=Fired&&Event.FirstChangeSeconds>=0;
 if(Fired)TriggerTime=Event.TriggerSeconds;
 if(Fired&&!VT)Details+=TEXT("\n발동 후 추가 도착 · ")+Count(Event.EverAtTrigger>=0&&Unique>=Event.EverAtTrigger?Unique-Event.EverAtTrigger:INDEX_NONE);
 Headline=Trial?TEXT("예외 시험 · 작업자 상태 확인 중"):TEXT("정상 실행 · 공급 ")+Source+TEXT(" · ")+Result[4];
 if(!ForeignTrial.IsEmpty()&&Config.Kind.IsEmpty())Headline=ForeignTrial+TEXT(" · ")+Result[4];
 if(EventOK){
  if(Event.Status==TEXT("waiting"))Headline=TEXT("예외 시험 대기 · ")+Source+TEXT(" 원료가 WH-101에 ")+Count(Config.Arrivals)+TEXT(" 이상 도착하면 ")+(VT?TEXT("VT 열림 고장"):TEXT("공급 압력 급락"))+TEXT(" · 현재 ")+Count(Event.ObservedArrivals);
  if(Event.Status==TEXT("active")){
   Headline=VT?TEXT("VT 열림 고장 발생 · ")+VTIntent:TEXT("공급 ")+Source+TEXT(" 압력 급락 발생");
   if(!Changed)Headline+=TEXT(" · 실제 변화 확인 중");
   else if(VT)Headline+=TEXT(" · ")+Position+TEXT(" · 열림 방향 이동 관측");
   else if(Event.ReadingValid){
    const bool Differs=!PlantControl::AppliedPressureMatches(Event.Observed,Event.Requested);
    Headline=TEXT("공급 ")+Source+(Differs?TEXT(" 압력 이탈"):TEXT(" 압력 요청값 일치"))+
      TEXT(" · 유효 요청 ")+Gauge(Event.Requested)+TEXT(" → 실제 ")+Gauge(Event.Observed);
   }else Headline+=TEXT(" · 압력 미확인");
  }
  if(Event.Status==TEXT("ended"))Headline=TEXT("고장 종료 · ")+Event.EndReason;
  if(Cancelled)Headline=Event.EndReason.Contains(TEXT("시험 취소"))?Event.EndReason:TEXT("시험 취소 · ")+Event.EndReason;
  if(Event.Status==TEXT("unreached"))Headline=Source+TEXT(" 계량 · 발생 조건 미도달 · ")+Event.EndReason;
  if(Event.EndSeconds>=0&&Fired){
   const FString After=VT?TEXT("VT · ")+Position:
    TEXT("공급 압력 · ")+FString(!KnownPa?TEXT("미확인"):PlantControl::AppliedPressureMatches(S.SupplierPressure(Supplier,true),S.SupplierPressure(Supplier,false))?TEXT("현재 요청값 복귀 확인"):TEXT("현재 요청값 복귀 대기"));
   Details+=TEXT("\n고장 해제 후 ")+After;
   if(Event.Status==TEXT("ended"))Headline+=TEXT(" · ")+After;
  }
  if(Cancelled&&!(R&&R->DecisionSeconds>=0))Headline+=TEXT(" · 계량 미확정 · 마지막 확인 도착 ")+Result[1];
 }
 if(Fired&&R&&R->DecisionSeconds>=0&&!R->Rejected)Headline+=TEXT(" · 고장 발생 · 목표 ")+Result[0]+TEXT(" 충족");
 struct FLine{double Time;FString Label;};
 TArray<FLine> Events;Events.Add({A.StartedSimulationSeconds,TEXT("배치 시작")});
 if(!ForeignTrial.IsEmpty())Events.Add({A.StartedSimulationSeconds,ForeignTrial});
 if(Trial&&!Config.Kind.IsEmpty()){
  Events.Add({Fired?Event.TriggerSeconds:-1,TEXT("발생 조건 충족")});
  Events.Add({Fired?Event.TriggerSeconds:-1,TEXT("고장 발동")});
  Events.Add({Changed?Event.FirstChangeSeconds:-1,TEXT("최초 물리 변화 관측")+(Changed?FString(TEXT(" · "))+(VT?N(Event.FirstChangeValue)+TEXT("°"):Gauge(Event.FirstChangeValue)):FString())});
  Events.Add({EventOK?Event.EndSeconds:-1,EventOK&&Event.EndSeconds>=0?Event.EndReason:FString(TEXT("고장 종료 또는 취소"))});
 }
 for(const auto& Item:RecoveryEvents)Events.Add({Item.Key,Item.Value});
 Events.Add({R?R->DecisionSeconds:-1,TEXT("계량 판정 · ")+Result[4]});
 Events.StableSort([](const FLine& L,const FLine& Rhs){return L.Time>=0&&(Rhs.Time<0||L.Time<Rhs.Time);});
 TArray<FString> Lines;for(const auto& E:Events)Lines.Add((E.Time>=0?At(E.Time):EventOK&&Event.EndSeconds>=0?FString(TEXT("미확인")):FString(TEXT("관측 대기")))+TEXT(" · ")+E.Label);
 Timeline=FString::Join(Lines,TEXT("\n"));
 Proof=FString::Printf(TEXT("배치 %s · 초기화 %lld · 계량 %lld · 스냅샷 %lld · %s"),*Batch.ToString(),Epoch,Capture,Sequence,*At(Seconds));
 if(R&&R->Seconds>=0)Proof+=TEXT("\n입자 집계 시각 · ")+At(R->Seconds);
 if(EventOK)Proof+=TEXT("\n예외 시험 사건 · ")+Event.BatchId.ToString()+TEXT(" · ")+Event.Kind;
 if(Fired)Proof+=TEXT("\n공급 ")+Source+TEXT(" · 발동 입자 ID ")+FString::JoinBy(Event.TriggerIds,TEXT(", "),[](int32 Id){return LexToString(Id);});
 for(const auto& Link:LinkedWarnings)Proof+=TEXT("\n")+Link.Value;
}

void FProcessTrialHistory::LinkWarning(const FGuid& Id,const FString& Key,const FString& Observation,double FirstSeconds)
{
 if(!Id.IsValid()||TriggerTime<0||FirstSeconds<TriggerTime||LinkedWarnings.Contains(Id))return;
 const FString Expected=(Config.Kind==TEXT("vt_open")?FString(TEXT("unexpected-open/")):FString(TEXT("pressure-drift/")))+Equipment;
 if(Key!=Expected)return;
 const FString Line=TEXT("공정 경고 기록 · ")+Observation+TEXT(" · ")+ProcessTrialPresentation::At(FirstSeconds)+TEXT(" · ")+Id.ToString();
 LinkedWarnings.Add(Id,Line);Proof+=TEXT("\n")+Line;
}
