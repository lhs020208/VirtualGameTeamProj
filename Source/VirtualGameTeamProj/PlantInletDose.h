#pragma once

#include "PlantSupplyABatch.h"
#include "powder/plant_pressure.hpp"

struct FPlantInletAperture
{
    static constexpr double MaxDegrees=89.8;
    double DiameterMm=0, MaxGapMm=0;
    double HoldDegrees=0, MinimumDegrees=0, BulkDegrees=0;
    static FPlantInletAperture ForSupplier(const powder::GranularConfig& Config, int32 Supplier, int32 InletGate);
    double TrimLimit(double RemainingGrains) const;
};

// Solver-thread controller for the inlet drive. The separate V101 cutoff consumes Delivered.
class FPlantInletDose
{
public:
    void Sync(const FPlantInletDoseTarget& Target, int64 Connection, int64 RecoveryTicket,
        const FPlantInletAperture& Aperture, double TargetGrains, int32 InitialCount);
    void Observe(const powder::GranularConfig& Config, int Gate,
        const powder::PlantActuatorState& Supply,
        const powder::PlantActuatorState& Inlet, const powder::PlantWeighingLoad& Load, double Time,
        FPlantSupplyABatch& Batch, const FPlantTransferTelemetry& Mass,
        const FPlantFeedPreparation& Preparation, const FPlantTransferSettings& Criteria,
        const std::vector<powder::Grain>& Points, bool MayClose, bool TraceSupplyClose=false);
    bool Current(int64 Capture,int32 Supplier) const {return Capture>0&&Scope.Capture==Capture&&Scope.Supplier==Supplier;}
    double BulkDegrees=0;
    double OpeningDegrees=BulkDegrees;
    bool Holding=false, Closing=false, Fault=false, Delivered=false, LoadReady=false;
    double PairedTime=-1;
    FString Reason;
private:
    TArray<int32> AtRequest, PreviousPassed;
    FPlantInletDoseTarget Scope;
    FPlantInletAperture Aperture;
    int64 ConnectionId=0, Ticket=0;
    double ArmedSeconds=-1, LastReport=-1;
    bool SmallDose=false, CarrierStroke=false, FinalGrains=false;
    bool LoggedSeat=false, HasTrim=false;
    double HoldStartKg=0, LargestBulkRunOnKg=0;
    double TrimReversalDegrees=0;
    int32 EmptyLimitPulses=0;
    double PreviousSensorKg=0, FilteredSensorKg=0, BulkMeanKg=0, PeakRate=0, SeatStableSince=-1, SeatIntegral=0, SeatWindow=0, PreviousMean=-1;
    int64 SeatSet=-1;
    double DryBulkSince=-1;
    double PulseStartKg=0, PulseOpened=-1, TrimDegrees=18;
};
