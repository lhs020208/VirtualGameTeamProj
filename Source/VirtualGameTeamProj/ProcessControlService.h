#pragma once

#include "CoreMinimal.h"
#include "ProcessControlTypes.h"
#include "ProcessAutoRun.h"
#include "ProcessRecipe.h"
#include "PlantSimulationMode.h"
#include "ProcessTrialHistory.h"
#include "ProcessControlService.generated.h"

class APowderPlantTest;

struct FProcessOperatorWarning
{
    FString Key, Equipment, Label, Observation, Action, Diagnostic;
    FGuid Occurrence;
    double FirstSimulationSeconds=0;
};

/** Single control owner for the explicitly bound plant. UI never writes actor/worker state. */
UCLASS(Config=Game)
class VIRTUALGAMETEAMPROJ_API UProcessControlService : public UObject
{
    GENERATED_BODY()
public:
    bool Attach(APowderPlantTest* Actor);
    bool ApplyParticleCounts(const TArray<int32>& Counts,FString& Reason);
    TArray<double> LoadedDiametersMm() const;
    FString ParticleChargeReason() const;
    bool SphereExceptionEnabled() const;
    FString SphereExceptionChangeReason() const;
    bool SetSphereException(bool Enabled,FString& Reason);
    FString ChargeComparison(int32 Supplier, double Now) const;
    FString ScaleBlock(double Now) const;
    FString ScaleNext() const;
    FString ScaleStatus(double Now) const;
    FString ScaleActionReason(const FString& Action,double Now) const;
    bool StepScale(const FString& Action,FString& Reason);
    void InvalidateScale();
    bool ApplyParticleSettings(const TArray<int32>& Counts,EPlantSimulationMode Mode,FString& Reason,const TArray<double>& Diameters={});
    static bool LoadParticleCounts(const FString& DataDirectory,TArray<int32>& Counts);
    static bool LoadParticleSettings(const FString& DataDirectory,TArray<int32>& Counts,EPlantSimulationMode& Mode,TArray<double>* Diameters=nullptr);
    void Detach();
    FProcessTrialHistory TrialHistory;
    void Tick();
    const TArray<FProcessOperatorWarning>& OperatorWarnings() const { return Warnings; }
    const TArray<FString>& WarningHistory() const { return WarningEvents; }
    FString InterventionText(const FString& Equipment,bool Compact=false) const;
    TArray<FString> InterventionHistory() const;
    FString WarningProcessState() const;
    FString WarningNextAction(const FProcessOperatorWarning& Warning) const;
    FProcessCommandRecord Request(const FString& Equipment, EProcessCommand Command, double Value, FGuid RequestId = FGuid());
    FProcessCommandRecord RequestForEpoch(FGuid RequestId, int64 Epoch, const FString& Equipment, EProcessCommand Command, double Value);
    // Shared operator admission. Web lease is renewed only by an authenticated relay heartbeat.
    FString WebLeaseId;
    double WebLeaseUntil=0;
    int64 WebLeaseEpoch=-1;
    bool WebDispatch=false;
    bool WebOwnsControl() const;
    FString LocalOperatorReason() const;
    FProcessCommandRecord RequestWeb(FGuid Id,int64 Epoch,const FString& Lease,const FString& Equipment,EProcessCommand Command,double Value);
    FProcessControlMachine State;
    FProcessAutoRun AutoRun;
    UPROPERTY(Config) FProcessAutoSettings AutoSettings;
    UFUNCTION(BlueprintPure,Category="Process UI|Automatic") FProcessAutoSnapshot GetAutomaticSnapshot() const { return AutoRun.State; }
    bool StartAutomaticA();
    FString RecipeStartReason(bool Exception,double Now,FString* InputKey=nullptr) const;
    bool StartRecipeExecution(const FString& Mode,int64 AppliedRevision,FString& Reason);
    UFUNCTION(BlueprintCallable) bool ResumeAutomaticBatch();
    UFUNCTION(BlueprintCallable) FString CheckAutomaticBatch();
    FString RecordRecoveryReview(double Now);
    FString RecoveryReviewKey() const;
    bool RecoveryPlanReviewed() const;
    UFUNCTION(BlueprintCallable) void AbandonAutomaticBatch();
    FString NewChargeReason() const;
    bool LoadNewCharge(FString& Reason);
    bool ApplyRecipe(const FProcessRecipe& Recipe,FString& Reason);
    UFUNCTION(BlueprintPure,Category="Process UI|Recipe") FProcessRecipe GetAppliedRecipe() const;
    UPROPERTY(Transient) FProcessRecipe RecipeMetadata;
    UPROPERTY(BlueprintReadOnly,Transient) int64 RecipeRevision=0;
    bool SetAutomaticBatchMode(EProcessBatchMode Mode,FString& Reason);
    bool SetAutomaticTargetMass(double TargetKg,double ToleranceKg,FString& Reason);
    bool SetAutomaticAdditive(bool Enabled,int32 Supplier,bool Scheduled,double TargetKg,double ToleranceKg,double Delay,FString& Reason);
    bool SetAutomaticBTargetMass(double TargetKg,double ToleranceKg,FString& Reason);
    bool SetAutomaticMixingDuration(double Seconds,FString& Reason);
    void ConfirmAutomaticUI(int64 Epoch,int64 TransferId,double Time) { AutoRun.ConfirmUI(Epoch,TransferId,Time); }
    void CancelAutomatic(const FString& Reason);
    FProcessCommandRecord RequestMixSpeed(FGuid Id,int64 Epoch,FGuid Batch,int64 MixRun,double RPM,const FString* WebLease=nullptr);
    FProcessCommandRecord RequestStagePressure(FGuid Id,int64 Epoch,FGuid Batch,FGuid Stage,int32 Supplier,int64 TransferId,const FString& Equipment,double Pa,const FString* WebLease=nullptr);
    FProcessCommandRecord RequestTransferReceiverPressure(FGuid Id,int64 Epoch,int64 TransferId,double Pa,FGuid ExpectedBatch=FGuid(),FString ExpectedLease=FString());
    FString WebTransferPressureReason(int64 Epoch,const FString& Lease,FGuid Batch,int64 TransferId,double Now) const;
    FProcessCommandRecord RequestWebTransferReceiverPressure(FGuid Id,int64 Epoch,const FString& Lease,FGuid Batch,int64 TransferId,double Pa);

    // Development trial limits in monotonic wall seconds; not certified operating limits.
    UPROPERTY(Config) double CommandTimeoutSeconds = 10;
    UPROPERTY(Config) double StopTimeoutSeconds = 30;
    // User-approved policies for ordinary play, also exercised without test overrides.
    UPROPERTY(Config) FString StopFailurePolicy = TEXT("Freeze");
    UPROPERTY(Config) FString ManualPausePolicy = TEXT("CloseThenPause");
    UPROPERTY(Config) FString PausedClosePolicy = TEXT("StopAll");
    APowderPlantTest* GetSource() const { return Source.Get(); }
private:
    bool TryLoadInitialForeignCharge();
    friend class FProcessOperatorWarningProjection;
    void ObserveOperatorWarnings(double Now);
    TArray<FProcessOperatorWarning> Warnings;
    TArray<FString> WarningEvents;
    void RecordWarningEvent(const FProcessOperatorWarning& Warning,bool Raised);
    int64 WarningConnection=-1, WarningEpoch=-1;
    FGuid WarningBatch;
    double WarningBatchSince=0;
    TSet<FGuid> ResolvedTimeouts;
    void UpdateWarningScope(double Now);
    void SetOperatorWarning(const FString& Kind,const FString& Equipment,bool Present,const FString& Label,
        const FString& Observation,const FString& Action,const FString& Diagnostic=FString());
    void ObserveCommandIntent(double Now);
    struct FIntentSample {
        int64 Revision=-1;
        FGuid Stage;
        double Target=0,ClosedAngle=0;
        bool Confirmed=false;
    };
    TMap<FString,FIntentSample> ValveIntent,PressureIntent;
    int64 IntentSequence=-1;
    FGuid IntentStop;
    struct FIntervention {
        FGuid Request,Batch,Stop;
        FString Before,Scope;
        bool Web=false;
    };
    TArray<FIntervention> Interventions;
    void RememberIntervention(const FProcessCommandRecord& R,bool Web);
    FString DescribeIntervention(const FIntervention& Event,const FProcessCommandRecord& R,bool Compact) const;
    FString ReviewedRecoveryKey;
    enum class EScaleStage { Idle, ZeroChecked, Loaded, Removed, Complete };
    EScaleStage ScaleStage=EScaleStage::Idle;
    int64 ScaleEpoch=-1, ScaleConnection=-1;
    FString ScaleLease;
    TWeakObjectPtr<APowderPlantTest> Source;
    FProcessControlTransport Transport();
};
