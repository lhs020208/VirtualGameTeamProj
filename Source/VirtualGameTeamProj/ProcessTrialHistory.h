#pragma once
#include "ProcessRecipe.h"
#include "PlantSimulationSnapshot.h"

// Read-only presentation for one batch, shared by the operator panel and web publisher.
struct FProcessTrialHistory
{
 FGuid Batch;
 int64 Epoch=-1,Capture=0,Sequence=-1;
 int32 Supplier=INDEX_NONE;
 double Seconds=-1;
 FString Mode,Equipment,Headline,Details,Timeline,Proof,ComparisonNote;
 TArray<FString> Result,Normal;
 void Begin(const FProcessRecipe& Recipe,const FProcessAutoSnapshot& Run,const FPlantSimulationSnapshot& Start,EPlantForeignCharge Charge=EPlantForeignCharge::None);
 void Observe(const FPlantSimulationSnapshot& S,const FProcessAutoSnapshot& Run);
 void LinkWarning(const FGuid& Occurrence,const FString& Key,const FString& Observation,double FirstSeconds);
 static const TArray<FString>& RowLabels();
private:
 FProcessRecipeException Config;
 FString ForeignTrial;
 FString ComparisonKey,ComparisonBlock;
 int64 StartRevision=0;
 TArray<int32> Stock;
 TSet<FString> Archived;
 int32 ComparedSupplier=INDEX_NONE;
 TMap<FGuid,FString> LinkedWarnings;
 double TriggerTime=-1;
 TArray<TPair<double,FString>> RecoveryEvents;
 double LastStop=-1,LastResume=-1;
};
