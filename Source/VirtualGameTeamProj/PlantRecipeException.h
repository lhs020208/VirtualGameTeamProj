#pragma once

#include "PlantSimulationSnapshot.h"
#include "PlantSupplyABatch.h"

// Owned by a single solver instance. Only its snapshot crosses the worker boundary.
struct FPlantRecipeException
{
 FPlantExceptionSnapshot Event;
 int64 AfterRevision=0;
 TSet<int32> Arrivals;
 bool RestorePending=false;
 bool Pending() const { return Event.Status==TEXT("waiting"); }
 bool Active() const { return Event.Status==TEXT("active"); }
 bool Pressure() const { return Event.Kind==TEXT("supply_pressure_drop"); }

 void Arm(const FPlantExceptionSnapshot& Plan,int64 Floor)
 {
  Event=Plan;Event.Status=TEXT("waiting");AfterRevision=Floor;Arrivals.Reset();RestorePending=false;
 }
 void Finish(const TCHAR* Status,const TCHAR* Reason,double Time)
 {
  if(!Active()&&!Pending())return;
  RestorePending=Active();Event.Status=Status;Event.EndReason=Reason;Event.EndSeconds=Time;
  UE_LOG(LogTemp,Display,TEXT("EXCEPTION_END batch=%s status=%s sim=%.9f reason=%s"),*Event.BatchId.ToString(),Status,Time,Reason);
 }
 void Scope(const FPlantSupplyABatch& Batch,double Time)
 {
  if(!Pending()&&!Active())return;
  const auto& Dose=Batch.Snapshot();
  if(Active()&&Time-Event.TriggerSeconds>=Event.DurationSeconds){Finish(TEXT("ended"),TEXT("지속 시간 종료"),Time);return;}
  // After onset the duration belongs to this actuator/reservoir. It never follows ActiveSupplier.
  if(Active())return;
  if(Event.Capture&&(Batch.ActiveSupplier()!=Event.Supplier||Dose.CaptureRevision!=Event.Capture||Dose.DoseFinalized)){
   Finish(TEXT("unreached"),TEXT("대상 계량 구간 종료"),Time);return;
  }
  if(!Event.Capture&&Dose.Valid&&Dose.CaptureRevision>AfterRevision&&Batch.ActiveSupplier()==Event.Supplier&&!Dose.DoseFinalized)
   Event.Capture=Dose.CaptureRevision;
 }
 void Sample(const FPlantSupplyABatch& Batch,double Time,double Requested,double Actual)
 {
  if(!Pending()||!Event.Capture||Batch.Snapshot().CaptureRevision!=Event.Capture||
     !Batch.Snapshot().Valid||Batch.Snapshot().UnknownCount||Batch.Snapshot().ForeignCount)return;
  for(int32 Id:Batch.CurrentWeighingIds())Arrivals.Add(Id);
  Event.ObservedArrivals=Arrivals.Num();
  if(Arrivals.Num()<Event.Threshold)return;
  Event.EverAtTrigger=Batch.ObservedUniqueArrivals();
  Event.Status=TEXT("active");Event.TriggerSeconds=Time;Event.RequestedAtTrigger=Requested;Event.ObservedAtTrigger=Actual;
  Event.TriggerIds=Arrivals.Array();Event.TriggerIds.Sort();
  UE_LOG(LogTemp,Display,TEXT("예외 시험 발생 batch=%s capture=%lld kind=%s target=%s sim=%.9f arrivals=%d"),
   *Event.BatchId.ToString(),Event.Capture,*Event.Kind,*Event.Target,Time,Event.TriggerIds.Num());
 }
 void Observe(double Time,double Request,double Actual)
 {
  if(!Pending()&&!Active()&&!RestorePending)return;
  Event.Requested=Request;Event.Observed=Actual;Event.ReadingValid=FMath::IsFinite(Actual);
  if(Active()&&Event.ReadingValid&&Event.FirstChangeSeconds<0&&
     (Pressure()?Actual==Event.PressurePa&&Actual!=Event.ObservedAtTrigger:Actual>Event.ObservedAtTrigger)){
   Event.FirstChangeSeconds=Time;Event.FirstChangeValue=Actual;
  }
 }
};
