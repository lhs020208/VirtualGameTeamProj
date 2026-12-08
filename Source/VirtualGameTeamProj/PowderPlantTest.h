#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "PlantSimulationSnapshot.h"
#include "ProcessControlTypes.h"
#include "PlantSimulationMode.h"
#include "PowderPlantTest.generated.h"
class UInstancedStaticMeshComponent;
class APlantVisibilityController;
class UProcessControlService;
struct FPlantRuntime;
class SWidget;

UENUM(BlueprintType)
enum class EPlantComputeBackend : uint8 {
 OpenCL UMETA(DisplayName="OpenCL"),
 Cuda UMETA(Hidden),
 CudaGraph UMETA(Hidden),
 CudaPtx UMETA(DisplayName="CUDA (preserved arithmetic)"),
 CudaPtxGraph UMETA(DisplayName="CUDA Graph (preserved arithmetic)")
};
struct FPlantDemoRuntime;
USTRUCT()
struct FPlantRotorVisual {
 GENERATED_BODY()
 UPROPERTY() TObjectPtr<AActor> Actor;
 UPROPERTY() FTransform Initial;
};
UCLASS()
class VIRTUALGAMETEAMPROJ_API APowderPlantTest:public AActor {
 GENERATED_BODY()
 TMap<AActor*,FTransform> ValveInitialTransforms;
 TArray<FVector> ValvePivotsCm,ValveAxesUE;

public:
 EPlantForeignCharge RequestedForeignCharge=EPlantForeignCharge::None;
 EPlantForeignCharge LoadedForeignCharge=EPlantForeignCharge::None;
 APowderPlantTest();~APowderPlantTest();
 virtual void BeginPlay() override;
 virtual void Tick(float DeltaSeconds) override;
 virtual void EndPlay(const EEndPlayReason::Type Reason) override;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ClampMin="0",ClampMax="4")) int32 SectionTest=0;
 UPROPERTY(EditAnywhere,Category="Plant|Test") FString DataDirectory=TEXT("SourceAssets/ProcessPlantPhysics");
 // Existing levels keep OpenCL. The isolated CUDA level opts in explicitly.
 // Applies on ResetSimulation. Supply is a fraction of nominal 24 V gearbox availability.
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive") bool PoweredValves=false;
 // V102 uses the V101 speed and power with its own shaft torque rating.
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive|V102",meta=(DisplayName="V102 Drive Torque (N m)",ClampMin="0.1")) double WHInletTorqueNm=10;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive|BV122|BV272 기준 시험값",meta=(DisplayName="90° 공칭 전행정 시간 (해석초)",Units="s",ClampMin="0")) double RHInletTravelSeconds=24;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive|BV122|BV272 기준 시험값",meta=(DisplayName="구동 토크 (N·m)",ClampMin="0")) double RHInletTorqueNm=100;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive|BV122|BV272 기준 시험값",meta=(DisplayName="정격 전력 (W)",ClampMin="0")) double RHInletElectricalW=45;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="0",ClampMax="1")) double ValvePowerFraction=1;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="0.1")) double SmallValveTorqueNm=10;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="0.1")) double LargeValveTorqueNm=100;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="1")) double SmallValveElectricalW=15;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="1")) double LargeValveElectricalW=45;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="0.1")) double SmallValveTravelSeconds=11;
 UPROPERTY(EditAnywhere,Category="Plant|Valve Drive",meta=(ClampMin="0.1")) double LargeValveTravelSeconds=24;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive") bool PoweredMixer=false;
 // All drive parameters apply on ResetSimulation; RPM remains the operator speed target.
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="1")) double MixerInputPowerW=1302;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0.001")) double MixerMaxTorqueNm=750;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0.001")) double MixerInertiaKgM2=60;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0.01",ClampMax="0.99")) double MixerDriveEfficiency=.8;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0",ClampMax="1")) double MixerPowerFraction=1;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0.1")) double MixerRampSeconds=2;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0")) double MixerBrakeTorqueNm=100;
 UPROPERTY(EditAnywhere,Category="Plant|Mixer Drive",meta=(ClampMin="0.1")) double MixerTripSeconds=2;
 UPROPERTY(EditAnywhere,Category="Plant|Compute") EPlantComputeBackend ComputeBackend=EPlantComputeBackend::OpenCL;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") FString ComputeDevice;
 // Opt-in only: old OpenCL/CUDA maps retain their original solver.
 UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Plant|Demo") bool DemoRealtime=false;
 UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Plant|Demo") bool DemoAutoCycle=false;
 // Presentation only. Apply changes with ResetSimulation; physical input stays unchanged.
 UPROPERTY(EditAnywhere,Category="Plant|Demo",meta=(ClampMin="1",ClampMax="10")) int32 DemoVisualCopies=10;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 DisplayedParticleCount=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 SolverParticleCount=0;
 // Blender-world metres. Per-level geometry settings; legacy levels retain defaults.
 UPROPERTY(EditAnywhere,Category="Plant|Geometry") FVector MixerPivotM=FVector(3,0,.9);
 // Observation bounds in solver metres, serialized by each level; legacy defaults are preserved.
 UPROPERTY(EditAnywhere,Category="Plant|Observation") FVector MixerBoundsMinM=FVector(2.25,-.45,.57);
 UPROPERTY(EditAnywhere,Category="Plant|Observation") FVector MixerBoundsMaxM=FVector(3.75,.45,1.31);
 UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Plant|Control") bool Running=true;
 UPROPERTY(meta=(DeprecatedProperty,DeprecationMessage="Simulation now runs without a rate cap; this saved value is ignored.")) double TargetRate=.1;
 UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Plant|Pressure") double SupplyGaugePa=0;
 UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Plant|Pressure") double WeighingGaugePa=0;
 UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Plant|Pressure") double ReceiverGaugePa=0;
 UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Plant|Pressure") int32 PressureStage=0;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") bool PressureManualOverride=false;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") FVector AppliedGaugePa=FVector::ZeroVector;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") double WeighingRegulatorM3s=0;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") double TransferFlowM3s=0;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") bool PressureApplied=false;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") FString PressureMessage;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Pressure") FString RunLogPath;
 UFUNCTION(BlueprintCallable,Category="Plant|Pressure") bool SetPressureTargets(double SupplyPa,double WeighingPa,double ReceiverPa);
 UFUNCTION(BlueprintCallable,Category="Plant|Pressure") bool ApplyPressurePreset(int32 StageIndex);
 UFUNCTION(BlueprintCallable,Category="Plant|Pressure") bool SavePressureProfile();
 UFUNCTION(BlueprintCallable,Category="Plant|Pressure") bool LoadPressureProfile();
 UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Plant|Control",meta=(ClampMin="0",ClampMax="3000")) double TestPressureDropPa=1000;
    // Existing LowPoly level serializes this property. Legacy levels keep their existing pressure model.
    UPROPERTY(EditAnywhere,Category="Plant|Pressure") bool RegulatedPressureEnabled=false;
 UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Plant|Control",meta=(ClampMin="0",ClampMax="30")) double MixerRPM=15;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ClampMin="0.000001",ClampMax="0.000025")) double FixedDt=.00001;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ClampMin="4",ClampMax="32")) int32 ContactIterations=8;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ToolTip="Physical seconds before an incomplete stage stops with a diagnostic, never teleports particles.")) double StageTimeoutSeconds=60;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ClampMin="0.01",ClampMax="1",ToolTip="Test valve schedule only. Remaining particles are retained, never discarded.")) double MinimumReceiverFraction=.98;
 UPROPERTY(EditAnywhere,Category="Plant|Test",meta=(ClampMin="0")) double ReceiverTransferSeconds=2.;
 UPROPERTY(EditAnywhere,Category="Plant|Transfer Observation",meta=(ToolTip="Provisional model-mass completion criteria. LowPoly requested-opening readiness reuses the stable simulation interval. Applied on initialization; no target-mass cutoff.")) FPlantTransferSettings TransferSettings;
 UPROPERTY(EditAnywhere,Category="Plant|Transfer Preparation",meta=(ClampMin="1",ToolTip="LowPoly trial wall-clock limit for a user-requested opening. Stability reuses TransferSettings.StableSimulationSeconds. Timeout cancels, never opens.")) double TransferPreparationTimeoutSeconds=1800;
 // Independent initial charge. Changing it resets the run, never rewrites a recipe/CSV.
 UPROPERTY(EditAnywhere,Category="Plant|Particles") bool OverrideParticleCounts=false;
 UPROPERTY(EditAnywhere,Category="Plant|Particles") TArray<int32> InitialParticleCountsOverride;
 UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Plant|Particles") EPlantSimulationMode SimulationMode=EPlantSimulationMode::Formal;
 UFUNCTION(BlueprintCallable,Category="Plant|Particles") bool SetParticleSimulationSettings(const TArray<int32>& Counts,EPlantSimulationMode Mode,FString& Reason);
 UFUNCTION(BlueprintCallable,Category="Plant|Particles") bool SetInitialParticleCounts(const TArray<int32>& Counts,FString& Reason);
 UFUNCTION(BlueprintPure,Category="Plant|Particles") TArray<int32> GetInitialParticleCounts() const {return InitialSupplierCounts;}
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 ParticleCount=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 InWeighingHopper=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 InReceiver=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") int32 InMixer=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") double PhysicalSeconds=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") double ActualRate=0;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") FString Stage;
 UPROPERTY(VisibleAnywhere,Category="Plant|Status") FString Error;
 UFUNCTION(CallInEditor,BlueprintCallable,Category="Plant") void ResetSimulation();
 UFUNCTION(CallInEditor,BlueprintCallable,Category="Plant") void ExportSnapshot();
 UFUNCTION(BlueprintCallable,Category="Plant") bool ExportSnapshotToFile(const FString& FilePath);
 UFUNCTION(BlueprintPure,Category="Plant|Read Only") FPlantSimulationSnapshot GetSimulationSnapshot() const;
 TSharedRef<SWidget> BuildSimulationPanel();
 UFUNCTION(BlueprintCallable,Category="Plant") void ToggleSupplier(int32 Index);
 UFUNCTION(BlueprintCallable,Category="Plant") void ToggleWeighingHopper();
 UFUNCTION(BlueprintCallable,Category="Plant") void ToggleReceiver();
 UFUNCTION(BlueprintCallable,Category="Plant") void ToggleMixer();
private:
    int64 RevokedPressureEpoch=-1,RevokedPressureRevision=0;
 friend class UProcessControlService;
#if WITH_DEV_AUTOMATION_TESTS
 friend class FChargeSetupTest;
#endif
 TWeakObjectPtr<UProcessControlService> ControlOwner;
 FPlantControlTargets ControlTargets;
 bool AutomaticCancelStopPending=false;
 bool ClaimControl(UProcessControlService* ServiceOwner);
 void ReleaseControl(UProcessControlService* ServiceOwner);
 bool ValidateControl(int64 Epoch, FString& Reason) const;
 bool SetProcessInlet(int32 Index,bool Open,int64 Epoch,int64& Revision,FString& Reason,FPlantInletDoseTarget Meter={});
 bool SetSupplierValve(int32 Index, bool Open, int64 Epoch, int64& Revision, FString& Reason, double TargetKg=-1, double ToleranceKg=0, int64 BatchRevision=0, FGuid RequestId=FGuid(), double Deadline=0);
 void RevokeDoseCutoff();
 bool SetWeighingValve(bool Open, int64 Epoch, int64& Revision, FString& Reason, bool Manual, double PreparationDeadline=0, int64 RequiredBatchRevision=0);
 void MaintainPreparedOpening(int64 Revision, bool KeepAlive);
 void RevokePreparedOpening();
 bool SetReceiverDischargeAir(bool Enabled, int64 Epoch, int64& Revision, FString& Reason);
 bool SetReceiverValve(bool Open, int64 Epoch, int64& Revision, FString& Reason, int64 RequiredBatchRevision=0, double Deadline=0);
 bool SetMixerEnabled(bool Enabled, int64 Epoch, int64& Revision, FString& Reason, int64 RequiredBatchRevision=0, double Deadline=0);
 bool SetLiveMixerRPM(double RPM,int64 Epoch,int64 MixRun,double EndSeconds,double Deadline,int64& Revision,FString& Reason);
 bool SetMixerRPM(double RPM, int64 Epoch, int64& Revision, FString& Reason);
    bool SetGaugePressure(int32 Target, double Pa, int64 Epoch, int64& Revision, FString& Reason,int64 TransferId=0,double Deadline=0,int32 Supplier=INDEX_NONE,int64 Capture=0,int32 ActiveSource=INDEX_NONE,bool AtFeedInlet=false);
    void RevokeTransferPressure();
    bool StagePressureRevokedBeforeUpload(int64 Epoch,int64 Revision) const {
        return Revision>0&&RevokedPressureEpoch==Epoch&&RevokedPressureRevision==Revision;
    }
 bool FinalizeADose(double TargetKg,double ToleranceKg,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,bool FullStock=false);
 bool CaptureInitialABatch(int64 Epoch,int64& Revision,FString& Reason,int32 Supplier=0);
 void CancelAutomaticControls();
 bool RecoverBatch(int64 Capture,int64 Epoch,FGuid Request,int64& Revision,FString& Reason,double Deadline);
 bool SetSupplyAPurge(bool PressureCommand, double Value, int64 Epoch, int64& Revision, FString& Reason,int32 Supplier=0);
 bool BeginAdditive(bool Scheduled,double Delay,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,int32 Supplier=2);
 bool TransitionBatch(bool Combine,int64 CaptureRevision,int64 Epoch,int64& Revision,FString& Reason,double Deadline,int32 Supplier=1);
 void MaintainSupplyAPurge(int64 Revision, bool KeepAlive);
 void RevokeSupplyAPurge();
 bool SetSimulationRunning(bool Run, int64 Epoch, int64& Revision, FString& Reason,FPlantInletDoseTarget Meter={});
 bool AdmitExceptionStart(const FPlantExceptionSnapshot& Plan,FString& Reason,TFunctionRef<bool()> StartBatch);
 void EndExceptionScope(bool Completed,bool NewNormalBatch=false);
 bool RequestAllClosed(int64 Epoch, int64& Revision, FString& Reason,bool InitialBatchStop=false);
 void PublishControls();
 bool LegacyControlsAllowed() const;
 bool AwaitingOperationStart=false;
 bool HasOperatedSinceInitialCharge=false;
 int64 SnapshotEpoch=0;
 TArray<int32> InitialSupplierCounts;
 TArray<float> LoadedRadiiM;
 TArray<double> NextChargeDiameterMm;
 float ParticleRadiusM=.00125f;
 FVector RotorPivotCm=FVector(300,0,90);
 TArray<bool> SupplierOpen;
 bool WeighingHopperOpen=false,AppliedHopperOpen=false;
 bool ReceiverOpen=false,AppliedReceiverOpen=false,MixerEnabled=false;
 uint32 AppliedSupplierMask=0;int32 CurrentPhase=0;
 void InitializeSuppliers();
 UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ForeignMeshes;
 UPROPERTY() TArray<TObjectPtr<UInstancedStaticMeshComponent>> Groups;
 UPROPERTY() TArray<FPlantRotorVisual> Rotor;
 UPROPERTY() TArray<TObjectPtr<AActor>> ValveVisuals;
 UPROPERTY() TObjectPtr<APlantVisibilityController> Display;
 TArray<FVector> VisualOffsets;
 FVector VisualScale=FVector::OneVector;
 TArray<TArray<FTransform>> InstanceTransforms;
 FPlantDemoRuntime* DemoRuntime=nullptr;
 FPlantRuntime* Runtime=nullptr;
 double LastShow=0;uint64 Generation=0;
 double SmokeSeconds=0,SmokeWallLimit=120,SmokeStart=0;bool SmokeShot=false;

 int32 SmokeWarmFrames=0;
 float PreviousMaxFPS=0,AppliedMaxFPS=0;
 void ApplySimulationFrameRate();
 double DemoTestSeconds=0,DemoTestStart=0,DemoLastFrame=0,DemoNextSample=0;
 int32 DemoWarmFrames=0,DemoAutoStage=-1,DemoShotStage=0,DemoCameraStage=0;
 TArray<double> DemoFrames;
 FString DemoOutput,DemoTrace;
 void TickDemo(double DeltaSeconds);
 void ResetDemoSimulation();void BeginDemoPlay();void ShowDemo();void TickDemoRuntime(float D);
 TSharedRef<SWidget> BuildDemoPanel();
 TSharedRef<SWidget> BuildPressurePanel();
 void Stop();void Show();void CacheRotor();
};
