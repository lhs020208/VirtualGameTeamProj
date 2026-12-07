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
 FString Stop(const FProcessControlMachine& M,double Now);
 FString RecoveryGuidance(const FProcessAutoRun& Run,const FProcessControlMachine& Machine,
     double Now,bool Reviewed,const FString& RecoveryReason);
 FString Movement(const FProcessAutoRun& Run,const FPlantSimulationSnapshot& S,bool Checked);
}
