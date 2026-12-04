#pragma once

#include "CoreMinimal.h"

// These bindings were checked against each saved level and its runtime.plant gate order.
// Resolving an exact object path is intentional: never choose the first actor by name/class.
namespace ProcessPlantBinding
{
inline const TCHAR* LowPolyMap = TEXT("/Game/ProcessPlant_20261111_LowPoly/L_ProcessPlant_LowPoly_1111");
inline const TCHAR* FlowTestMap = TEXT("/Game/ProcessPlant_20261029/L_ProcessPlant_FlowTest");

inline FString SourcePath(const FString& Map)
{
    if(Map == LowPolyMap)
        return TEXT("/Game/ProcessPlant_20261111_LowPoly/L_ProcessPlant_LowPoly_1111.L_ProcessPlant_LowPoly_1111:PersistentLevel.PowderPlantTest_0");
    if(Map == FlowTestMap)
        return TEXT("/Game/ProcessPlant_20261029/L_ProcessPlant_FlowTest.L_ProcessPlant_FlowTest:PersistentLevel.PowderPlantTest_0");
    return FString();
}

inline bool IsLowPoly(const FString& Source)
{
    return Source.Contains(TEXT("/ProcessPlant_20261111_LowPoly/"));
}

inline const TCHAR* SupplierId(int32 Index)
{
    static const TCHAR* const Ids[]={TEXT("supply-a"),TEXT("supply-b"),TEXT("supply-c"),TEXT("supply-d"),TEXT("supply-e"),TEXT("supply-f")};
    return Index>=0&&Index<6?Ids[Index]:TEXT("");
}
inline int32 SupplierIndex(const FString& Id)
{
    const TCHAR* Ids[] = {TEXT("supply-a"), TEXT("supply-b"), TEXT("supply-c"),
                         TEXT("supply-d"), TEXT("supply-e"), TEXT("supply-f")};
    for(int32 I=0; I<UE_ARRAY_COUNT(Ids); ++I) if(Id == Ids[I]) return I;
    return INDEX_NONE;
}

inline FString InletId(int32 Index)
{
    if(Index==6)return TEXT("receiver-inlet");
    return Index>=0&&Index<6?FString::Printf(TEXT("inlet-%c"),'a'+Index):FString();
}
inline int32 InletIndex(const FString& Id)
{
    if(Id==TEXT("receiver-inlet"))return 6;
    return Id.Len()==7&&Id.StartsWith(TEXT("inlet-"),ESearchCase::CaseSensitive)&&Id[6]>='a'&&Id[6]<='f'?Id[6]-'a':INDEX_NONE;
}
// One equipment command target per physical valve. MX-301 has the same feed
// valve as the RH-201 discharge. The WH outlet uses the runtime VT model.
inline FString ValveLabel(const FString& Id)
{
    const int32 Inlet=InletIndex(Id);
    if(Inlet==6)return TEXT("BV122 · RH-201 입구");
    if(Inlet!=INDEX_NONE)return FString::Printf(TEXT("V102%c · WH-101의 %c 입구"),'A'+Inlet,'A'+Inlet);
    const int32 Supplier = SupplierIndex(Id);
    if (Supplier != INDEX_NONE)
        return FString::Printf(TEXT("V101%c · 공급 %c 출구"), 'A'+Supplier, 'A'+Supplier);
    if (Id == TEXT("weigher")) return TEXT("VT · WH-101 출구");
    if (Id == TEXT("receiver")) return TEXT("BV272 · RH-201 출구 / MX-301 입구");
    return FString();
}

inline bool SupportedCount(int32 Count) { return Count == 3 || Count == 6; }
}
