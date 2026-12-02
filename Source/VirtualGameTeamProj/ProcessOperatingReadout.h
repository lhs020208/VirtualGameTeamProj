#pragma once
#include "ProcessAutoRun.h"

namespace ProcessOperatingReadout
{
 struct FDose { FString Status, Detail; };
 FDose Dose(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& A);
 FString Valve(const FPlantSimulationSnapshot& S,int32 Index);
 FString Stop(const FProcessControlMachine& M,double Now);
 FString Movement(const FProcessAutoRun& Run,const FPlantSimulationSnapshot& S,bool Checked);
}
