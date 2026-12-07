#pragma once
#include "ProcessAutoRun.h"

namespace ProcessOperatingReadout
{
 // Presentation only. PressurePair takes kPa(g); flow in the snapshot is m³/s.
 FString PressurePair(int32 Supplier,double SenderKPa,double ReceiverKPa,bool Applied);
 FString HopperPressures(const FString& Equipment,const FProcessControlMachine& Machine,
     const FProcessAutoSnapshot& Run,const FProcessAutoSettings& Settings,double Now);
 struct FDose { FString Status, Detail; };
 FDose WeighingResult(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A,int32 Supplier);
 FDose Dose(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A);
 FString Valve(const FPlantSimulationSnapshot& S,int32 Index);
 struct FReceiverDischarge
 {
  FString ValvePosition=TEXT("현재 위치 미확인");
  FString Air=TEXT("배출 공압 미확인");
  FString Flow=TEXT("미확인");
  FString Arrival=TEXT("미확인");
  bool FlowKnown=false;
 };
 FReceiverDischarge ReceiverDischarge(const FPlantSimulationSnapshot& S,bool Fresh);
 // Read-only help for the VT open and RH-201 air start buttons.
 FString ManualStartGuide(const FProcessControlMachine& M,const FProcessAutoSnapshot& Run,
     EProcessCommand Command,double Now);
 FString Stop(const FProcessControlMachine& M,double Now);
 FString RecoveryGuidance(const FProcessAutoRun& Run,const FProcessControlMachine& Machine,
     double Now,bool Reviewed,const FString& RecoveryReason);
 FString Movement(const FProcessAutoRun& Run,const FPlantSimulationSnapshot& S,bool Checked);
}
