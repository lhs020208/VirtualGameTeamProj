#pragma once

#include "PlantTransferTelemetry.h"
#include "ProcessControlTypes.h"

/** Worker-owned admission check. Observes real particles; never moves/removes them or changes physics. */
class FPlantFeedPreparation
{
public:
    FPlantFeedPreparation(const powder::GranularConfig& Config, const std::vector<powder::PlantRoute>& Routes,
        const FPlantTransferTelemetry& Telemetry, double RequiredStableSeconds, bool Enabled);
    // A supply residual is downstream of a real supply gate and upstream of WH ownership.
    enum class EPassage : uint8 { Upstream, Observing, Passed, Returned, Unverified };
    void TrackPoweredGates(const std::vector<powder::Grain>& Positions, const TArray<int32>& Sources,
        const std::vector<powder::PlantActuatorState>& Valves, double Time);
    EPassage Passage(int32 Id) const { return Tracks.IsValidIndex(Id) ? Tracks[Id].State : EPassage::Unverified; }
    struct FClosingForecast {
        bool Valid=false;
        TArray<int32> Ids;
        double Kg=0;
        int32 Count=0, FirstId=INDEX_NONE;
        double ArrivalSeconds=0, WindowSeconds=0;
    };
    FClosingForecast ForecastClosing(int32 Supplier,const std::vector<powder::Grain>& Velocities,
        const powder::PlantActuatorState& Valve,const powder::PlantActuatorSettings& Drive,double StepSeconds) const;
    bool HasPassageHistory(int32 Id) const { return Tracks.IsValidIndex(Id) && Tracks[Id].Passed; }
    bool AtSupplyGate(int32 Id) const { return Tracks.IsValidIndex(Id) && Tracks[Id].InThroat; }
    bool InSupplier(int32 Supplier,const powder::Grain& Position) const;
    int32 SupplyPath(const powder::Grain& Position, int32 Id=INDEX_NONE) const;
    bool UpstreamOfInlet(int32 Path,const powder::Grain& Position,int32 Id) const;
    bool HeldBeforeInlet(int32 Path,const powder::Grain& Position,int32 Id) const;
    void CountSupplyConnectors(const std::vector<powder::Grain>& Positions,int32 (&Counts)[6],double* MassKg=nullptr) const;
    int32 SupplyAInventory(const std::vector<powder::Grain>& Positions,int32 Supplier=0) const;
    void SyncIntent(const FPlantControlTargets& Control, double Time, double WallTime);
    bool Evaluate(const std::vector<powder::Grain>& Positions, double Time, double WallTime,
        const FPlantControlTargets& Control, uint32 AppliedSuppliers, bool ContinuingTransfer, bool PurgeApplied=false, double PurgeFlow=0, double PurgePressure=0, bool ResumingStroke=false);
    bool RejectOpening(const FString& Reason) { return Fail(Reason); }
    void Opened(double BaselineTime, double AppliedTime);
    const FPlantFeedPreparationSnapshot& Snapshot() const { return State; }
private:
    struct FCell { FVector3d A, B; double RA, RB; bool Rectangular; };
    struct FSupply { TArray<FCell> Cells,Upstream; FBox3d Bounds{ForceInit}; powder::Grain Gate{}; double InletStation=-1; FBox3d InletAndOutletBounds{ForceInit}; bool InletClosed=false; };
    struct FTrack {
        FVector3d Previous = FVector3d::ZeroVector;
        EPassage State = EPassage::Unverified;
        int32 Source = INDEX_NONE;
        bool Passed = false, InThroat = false;
        TOptional<double> ClearDepth;
    };
    static double RouteStation(const FSupply& Supply,const FVector3d& P);
    TArray<FTrack> Tracks;
    double TrackTime = -1;
    bool Powered = false, TracePassage = false;
    std::vector<float> ParticleRadii;
    TArray<FSupply> Supplies;
    const FPlantTransferTelemetry& Mass;
    size_t Count;
    double Radius, RequiredStable, StableSince = -1, LastTime = -1;
    int64 LastControlRevision = -1;
    FString GeometryError;
    TArray<int32> StableIds;
    FPlantFeedPreparationSnapshot State;
    void ResetStability();
    bool Fail(const FString& Reason, EPlantFeedPreparationState Result = EPlantFeedPreparationState::Failed);
};
