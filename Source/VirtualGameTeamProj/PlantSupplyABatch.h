#pragma once
#include "PlantFeedPreparation.h"
#include "PlantMixerGeometry.h"

// Stable ID membership comes from the original charge's supplier column, never particle type/colour.
class FPlantSupplyABatch
{
public:
    FPlantSupplyABatch(const powder::GranularConfig& Config, const TArray<int32>& SupplierById,
        const FPlantTransferTelemetry& Mass, const FPlantFeedPreparation& Preparation, bool Enabled);
    void Observe(const std::vector<powder::Grain>& Positions, double Time);
    bool SelectedForTransfer(int32 Id) const {return State.DoseFinalized&&SelectedDose.IsValidIndex(Id)&&SelectedDose[Id];}
    bool InMixer(const powder::Grain& P) const {return Geometry.Classify(P)==EPlantMixerRegion::Mixer;}
    void ObserveTransitArrivals(const std::vector<powder::Grain>& Positions);
    void InvalidateCapture();
    FPlantBatchRecoverySnapshot Recovery;
    void RecoveryRevoked(){Recovery.Ticket=0;}
    bool AdmitRecovery(const std::vector<powder::Grain>& P,double Time,int64 Capture,int64 Revision,FGuid Request);
    bool RecoveryValid() const {return Recovery.Ticket>0&&Recovery.Valid&&Recovery.ForeignIds.IsEmpty();}
    void ObserveMix(double Time,bool Automatic,double AppliedRPM);

    bool BeginAdditive(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,bool Scheduled,double Delay,int32 Supplier=2);
    void ObserveAdditiveReady(double Time,bool ClosedAndVented);
    bool AdditiveActive() const {return Sequential.AdditiveActive;}
    bool AdditiveScheduled() const {return Sequential.AdditiveActive&&Sequential.AdditiveScheduled;}
    const FPlantMixerFeedSnapshot& MixerStartSnapshot() const {return AdditiveScheduled()?InitialFeed:Feed;}
    const FPlantMixerFeedSnapshot& InitialMixerSnapshot() const {return InitialFeed;}
    FPlantWeighingReport& WeighingReport(){return Sequential.Materials[ActiveSupplier()].Weighing;}
    int32 ActiveSupplier() const {return Sequential.ActiveSupplier;}
    const FPlantSequentialBatchSnapshot& SequentialSnapshot() const {return Sequential;}
    bool Transition(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,bool Combine,int32 Supplier=1);
    void RejectTransition(int64 Revision,const FString& Reason){Sequential.RejectedRevision=Revision;Sequential.Reason=Reason;}

    bool Capture(const std::vector<powder::Grain>& Positions, double Time, int64 Revision,int32 Supplier=0);
    bool VerifyOpening(const std::vector<powder::Grain>& Positions, double Time, int64 Revision);
    bool FinalizeDose(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision,double TargetKg,double ToleranceKg,bool FullStock=false,int32 RequiredCount=0);
    void RejectDose(int64 Revision,const FString& Reason,double DecisionTime=-1);
    void SupplyCloseRequested(const std::vector<powder::Grain>& P,double Time,int64 Revision);
    void ResetSupplyClosure();
    void SupplyClosed(const std::vector<powder::Grain>& P,double Time,int64 Revision);
    int32 ObservedUniqueArrivals() const { return ArrivalCapture==State.CaptureRevision?SeenInWeigher.Num():INDEX_NONE; }
    const TArray<int32>& CurrentWeighingIds() const { return WeighingIds; }
    const FPlantABatchSnapshot& Snapshot() const { return State; }
    const FPlantMixerFeedSnapshot& MixerSnapshot() const { return Feed; }
    bool BeginMixerFeed(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 OpeningRevision);
    bool AdmitMixerStart(const std::vector<powder::Grain>& P,double Time,int64 CaptureRevision,int64 Revision);
    void ReceiverClosed(double Time,int64 Revision);
    void MixerApplied(double Time,int64 Revision,double RPM);
    void RejectDownstream(int64 Revision,const FString& Reason);
private:
    FPlantABatchSnapshot State;
    FPlantSequentialBatchSnapshot Sequential;
    TArray<int32> Labels;
    bool PoweredValves=false;
    // Both sets are sampled in particle ID order, within the current supply capture.
    TArray<int32> CloseRequestedIds,ClosedPassedIds;
    bool LayoutValid=false;
    TArray<uint8> Cohorts[6];
    void SelectSource(int32 Supplier);


    FPlantMixerGeometry Geometry;
    FPlantMixerFeedSnapshot Feed,InitialFeed;
    FPlantTransferSettings Criteria;
    TArray<uint8> ExistingMixer, UnexpectedSeen;
    double StableSince=-1;
    TArray<uint8> IsA, SelectedDose;
    TArray<int32> WeighingIds;
    int64 ArrivalCapture=0;
    TSet<int32> SeenInWeigher;
    double SeenKg=0;
    double WeighingStableSince=-1;

    const FPlantTransferTelemetry& Mass;
    const FPlantFeedPreparation& Preparation;

    TArray<uint8> ForeignSeen;
    double ReadyMixSeconds=-1;
    double MixLastTime=-1;
    bool MixWasAutomatic=false;
    int64 LastRecoveryAttempt=0;
    void Foreign(int32 Id,const FString& Region);

};
