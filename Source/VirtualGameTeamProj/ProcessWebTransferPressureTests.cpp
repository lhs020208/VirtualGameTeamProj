#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ProcessWebCommands.h"
#include "ProcessWebTransferPressure.h"
#include "ProcessControlService.h"
#include <limits>
namespace {
TSharedPtr<FJsonObject> PressureCommand(){auto O=MakeShared<FJsonObject>();O->SetNumberField(TEXT("command_version"),1);O->SetStringField(TEXT("request_id"),FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens));O->SetStringField(TEXT("run_id"),TEXT("cpu-run"));O->SetStringField(TEXT("epoch"),TEXT("1"));O->SetStringField(TEXT("lease_id"),TEXT("cpu-lease"));O->SetStringField(TEXT("equipment"),TEXT("receiver"));O->SetStringField(TEXT("kind"),TEXT("transfer_pressure"));O->SetStringField(TEXT("unit"),TEXT("kPa(g)"));O->SetNumberField(TEXT("value"),-1);O->SetStringField(TEXT("batch_id"),FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens));O->SetStringField(TEXT("transfer_id"),TEXT("9007199254740993"));return O;}
UProcessControlService* Ready(double Now){auto* S=NewObject<UProcessControlService>();auto& M=S->State;auto& P=M.Snapshot;auto& A=S->AutoRun.State;
 M.Connected=true;M.ManualGranted=true;M.Connection=3;M.AutomationActive=true;P.Epoch=1;P.Sequence=21;P.Validity=EPlantValueValidity::Valid;P.PublishedWallSeconds=Now;P.PhysicalSeconds=7;P.Execution=EPlantExecutionState::Running;P.RequestedRunning=true;P.PressureControlEnabled=P.AppliedPressureValid=true;
 P.RequestedSuppliers.Init(false,6);P.RequestedHopperOpen=P.AppliedHopperOpen=true;P.RequestedGaugePressurePa=P.AppliedGaugePressurePa=FVector(0,500,-500);P.SupplyABatch.DoseFinalized=true;
 P.Transfer.Id=9007199254740993LL;P.Transfer.Validity=EPlantValueValidity::Valid;P.Transfer.State=EPlantTransferState::Moving;P.Transfer.BaselineKg=.1;P.Transfer.CarrierFlowValid=true;P.Transfer.CalculatedCarrierFlowM3s=.04;
 A.RunId=FGuid::NewGuid();A.Active=true;A.Stage=EProcessAutoStage::Transferring;A.Epoch=P.Epoch;A.Connection=M.Connection;A.TransferId=P.Transfer.Id;A.BatchMode=EProcessBatchMode::TargetMass;A.LockedTransferPressurePa=P.AppliedGaugePressurePa;
 S->WebLeaseId=TEXT("cpu-lease");S->WebLeaseEpoch=1;S->WebLeaseUntil=Now+30;return S;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebTransferContract,"ProcessWeb.TransferPressure.ContractAndScope",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FWebTransferContract::RunTest(const FString&){
 auto O=PressureCommand();ProcessWebCommands::FCommand C;FString Why;TestTrue(TEXT("dedicated command accepted"),ProcessWebCommands::Decode(O,C,Why));TestEqual(TEXT("kPa converted exactly once to Pa"),C.Value,-1000.);TestEqual(TEXT("lossless transfer cursor"),C.TransferId,9007199254740993LL);
 const auto Fp=C.Fingerprint();C.TransferId++;TestNotEqual(TEXT("transfer belongs to immutable payload"),C.Fingerprint(),Fp);
 for(double V:{-1.001,.001,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity()}){O->SetNumberField(TEXT("value"),V);TestFalse(TEXT("no clamping/nonfinite"),ProcessWebCommands::Decode(O,C,Why));}O->SetNumberField(TEXT("value"),-.5);
 for(const auto& Pair:TArray<TPair<FString,FString>>{{TEXT("transfer_id"),TEXT("0")},{TEXT("transfer_id"),TEXT("01")},{TEXT("transfer_id"),TEXT("9223372036854775808")},{TEXT("batch_id"),TEXT("00000000-0000-0000-0000-000000000000")},{TEXT("equipment"),TEXT("weigher")},{TEXT("unit"),TEXT("Pa")}}){auto Bad=PressureCommand();Bad->SetStringField(Pair.Key,Pair.Value);TestFalse(TEXT("scope/type/unit rejected"),ProcessWebCommands::Decode(Bad,C,Why));}
 for(const TCHAR* Key:{TEXT("value"),TEXT("command_version")}){auto Bad=PressureCommand();Bad->SetStringField(Key,TEXT("-1"));TestFalse(TEXT("JSON numeric strings rejected"),ProcessWebCommands::Decode(Bad,C,Why));}
 const double Now=FPlatformTime::Seconds();auto* S=Ready(Now);auto& P=S->State.Snapshot;auto& A=S->AutoRun.State;auto Reason=[&](){return S->WebTransferPressureReason(1,TEXT("cpu-lease"),A.RunId,A.TransferId,Now);};TestTrue(TEXT("same original admission"),Reason().IsEmpty());
 TestFalse(TEXT("wrong operator"),S->WebTransferPressureReason(1,TEXT("other"),A.RunId,A.TransferId,Now).IsEmpty());TestFalse(TEXT("old epoch"),S->WebTransferPressureReason(0,TEXT("cpu-lease"),A.RunId,A.TransferId,Now).IsEmpty());TestFalse(TEXT("other batch"),S->WebTransferPressureReason(1,TEXT("cpu-lease"),FGuid::NewGuid(),A.TransferId,Now).IsEmpty());TestFalse(TEXT("other transfer"),S->WebTransferPressureReason(1,TEXT("cpu-lease"),A.RunId,A.TransferId+1,Now).IsEmpty());
 P.AppliedReceiverOpen=true;TestFalse(TEXT("open receiver blocked"),Reason().IsEmpty());P.AppliedReceiverOpen=false;P.AppliedHopperOpen=false;TestFalse(TEXT("closed weighing outlet blocked"),Reason().IsEmpty());P.AppliedHopperOpen=true;P.SupplyABatch.DoseFinalized=false;TestFalse(TEXT("unfinalized dose blocked"),Reason().IsEmpty());P.SupplyABatch.DoseFinalized=true;P.Transfer.State=EPlantTransferState::Complete;TestFalse(TEXT("completion wins"),Reason().IsEmpty());P.Transfer.State=EPlantTransferState::Moving;P.PublishedWallSeconds=Now-3;TestFalse(TEXT("stale blocked"),Reason().IsEmpty());P.PublishedWallSeconds=Now;
 auto R=S->RequestWebTransferReceiverPressure(FGuid::NewGuid(),1,TEXT("cpu-lease"),FGuid::NewGuid(),A.TransferId,-1000);TestEqual(TEXT("wrapper reuses forced rejection"),R.Status,EProcessCommandStatus::Rejected);
 // No Actor in CPU fixture: a valid request must be rejected after Tick disconnects, never sent.
 R=S->RequestWebTransferReceiverPressure(FGuid::NewGuid(),1,TEXT("cpu-lease"),A.RunId,A.TransferId,-1000);TestEqual(TEXT("post-Tick connection recheck fails closed"),R.Status,EProcessCommandStatus::Rejected);return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebTransferProjection,"ProcessWeb.TransferPressure.ConfirmedSnapshot",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FWebTransferProjection::RunTest(const FString&){
 const double Now=FPlatformTime::Seconds();auto* S=Ready(Now);auto& M=S->State;auto& P=M.Snapshot;auto& A=S->AutoRun;auto O=PressureCommand();O->SetStringField(TEXT("batch_id"),A.State.RunId.ToString(EGuidFormats::DigitsWithHyphens));ProcessWebCommands::FCommand C;FString Why;ProcessWebCommands::Decode(O,C,Why);
 int Calls=0;FProcessControlTransport Send=[&](EProcessCommand Cmd,const FString& Id,double Pa,int64,int64& Rev,FString&){++Calls;TestEqual(TEXT("existing pressure transport"),Cmd,EProcessCommand::Pressure);TestEqual(TEXT("existing receiver target"),Id,FString(TEXT("receiver")));TestEqual(TEXT("worker Pa"),Pa,-1000.);Rev=9;return true;};
 auto R=A.RequestReceiverPressure(C.Id,C.Epoch,C.TransferId,C.Value,M,Now,Send);TestTrue(TEXT("worker response pending"),R.IsPending());A.RequestReceiverPressure(C.Id,C.Epoch,C.TransferId,C.Value,M,Now,Send);TestEqual(TEXT("same UUID one send"),Calls,1);
 auto J=ProcessWebTransferPressure::Describe(*S,Now);TestEqual(TEXT("accepted requested separate"),J->GetNumberField(TEXT("requested_pa")),-1000.);TestEqual(TEXT("no optimistic applied pressure"),J->GetNumberField(TEXT("applied_pa")),-500.);TestEqual(TEXT("old snapshot flow"),J->GetNumberField(TEXT("flow_m3_s")),.04);TestFalse(TEXT("pending disables new request"),J->GetBoolField(TEXT("available")));
 auto New=P;New.Sequence++;New.PhysicalSeconds+=.01;New.PublishedWallSeconds=Now+.01;New.RequestedControlRevision=New.ProcessedControlRevision=New.PressureAppliedRevision=9;New.RequestedGaugePressurePa.Z=New.AppliedGaugePressurePa.Z=-1000;New.PressureAppliedSimulationSeconds=New.PhysicalSeconds;New.Transfer.CalculatedCarrierFlowM3s=.07;M.Observe(New,Now+.01,Send);TestTrue(TEXT("existing observer confirms worker response"),A.ObserveReceiverPressure(M,Why));
 J=ProcessWebTransferPressure::Describe(*S,Now+.01);TestEqual(TEXT("confirmed actual"),J->GetNumberField(TEXT("applied_pa")),-1000.);TestEqual(TEXT("same confirmed snapshot flow"),J->GetNumberField(TEXT("flow_m3_s")),.07);TestEqual(TEXT("sequence same"),J->GetStringField(TEXT("sequence")),LexToString(New.Sequence));TestFalse(TEXT("no longer pending"),J->GetBoolField(TEXT("pending")));TestEqual(TEXT("recipe untouched"),A.State.LockedTransferPressurePa.Z,-500.);TestEqual(TEXT("cohort baseline untouched"),M.Snapshot.Transfer.BaselineKg,.1);
 J=ProcessWebTransferPressure::Describe(*S,Now+3);TestTrue(TEXT("stale pressure null"),J->Values[TEXT("applied_pa")]->IsNull());TestTrue(TEXT("stale flow null"),J->Values[TEXT("flow_m3_s")]->IsNull());
 M.Snapshot.AppliedReceiverOpen=true;J=ProcessWebTransferPressure::Describe(*S,Now+.01);TestTrue(TEXT("closed path flow unknown not zero"),J->Values[TEXT("flow_m3_s")]->IsNull());
 M.Snapshot.Transfer.Id++;A.State.TransferId++;J=ProcessWebTransferPressure::Describe(*S,Now+.01);TestTrue(TEXT("next transfer old requested cleared"),J->Values[TEXT("requested_pa")]->IsNull());TestEqual(TEXT("no new command on projection"),Calls,1);
 M.Snapshot.Validity=EPlantValueValidity::Error;J=ProcessWebTransferPressure::Describe(*S,Now+.01);TestTrue(TEXT("error snapshot simulation time is null like main envelope"),J->Values[TEXT("simulation_seconds")]->IsNull());TestTrue(TEXT("error pressure unknown not zero"),J->Values[TEXT("applied_pa")]->IsNull());return true;
}
// A zero-charge level cannot enter the automatic weighed-transfer stage. Replay the
// worker's partial VT stroke to exercise admission, the command and its exact receipt.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebOpeningWHPressure,"ProcessWeb.TransferPressure.OpeningWeigher",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FWebOpeningWHPressure::RunTest(const FString&){
 const double Now=FPlatformTime::Seconds();
 auto* Service=Ready(Now);auto& M=Service->State;auto& S=M.Snapshot;
 auto& Run=Service->AutoRun;auto& A=Run.State;
 A.Stage=EProcessAutoStage::OpenWeigher;A.ExpectedPressurePa=A.LockedTransferPressurePa;
 A.PressureStageToken=FGuid::NewGuid();A.PendingRequest=FGuid::NewGuid();
 auto& Open=M.History.Add(A.PendingRequest);Open.RequestId=A.PendingRequest;Open.Command=EProcessCommand::Valve;
 Open.EquipmentId=TEXT("weigher");Open.Value=1;Open.Connection=M.Connection;Open.Epoch=S.Epoch;
 Open.BaselineSequence=S.Sequence-1;Open.Revision=S.ProcessedControlRevision=S.Transfer.OpeningControlRevision=8;
 S.ValveActuators.SetNum(15);S.InletCount=7;S.RequestedInlets=1u<<6;
 auto& VT=S.ValveActuators[6];VT.Open=VT.Closed=false;VT.AngleDegrees=24;VT.AngularSpeedDegrees=7;
 auto& BV=S.ValveActuators[14];BV.Closed=false;BV.Open=false;
 TestFalse(TEXT("waiting for BV122 end switch"),Run.PressureUnavailable(M,Now,TEXT("weigher")).IsEmpty());
 BV.Open=true;BV.AngleDegrees=90;
 TestTrue(TEXT("WH control enabled during confirmed VT opening"),Run.PressureUnavailable(M,Now,TEXT("weigher")).IsEmpty());
 TestFalse(TEXT("receiver remains locked until transfer"),Run.PressureUnavailable(M,Now,TEXT("receiver")).IsEmpty());
 int Calls=0;
 FProcessControlTransport Send=[&](EProcessCommand Cmd,const FString& Id,double Pa,int64,int64& Rev,FString&){
  ++Calls;TestTrue(TEXT("only WH pressure sent"),Cmd==EProcessCommand::Pressure&&Id==TEXT("weigher")&&Pa==600);Rev=9;return true;
 };
 auto Request=Run.RequestStagePressure(FGuid::NewGuid(),S.Epoch,S.Transfer.Id,600,M,Now,Send,TEXT("weigher"));
 if(!TestTrue(TEXT("pressure accepted"),Request.IsPending()))return false;
 auto Next=S;++Next.Sequence;Next.PublishedWallSeconds=Now+.1;Next.PhysicalSeconds+=.03;
 Next.RequestedGaugePressurePa.Y=Next.AppliedGaugePressurePa.Y=600;
 Next.ProcessedControlRevision=Next.PressureAppliedRevision=Next.ScopedPressureAppliedRevision=9;
 M.Observe(Next,Now+.1,Send);
 FString Why;TestTrue(TEXT("exact confirmation at same transfer"),Run.ObserveReceiverPressure(M,Why)&&!A.ReceiverPressurePending);
 TestEqual(TEXT("no repeated valve opening"),Calls,1);
 return true;
}
#endif
