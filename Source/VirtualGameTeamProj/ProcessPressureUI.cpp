#include "ProcessControlUI.h"
#include "ProcessControlService.h"
#include "ProcessDisplay.h"
#include "ProcessOperatingReadout.h"
#include "ProcessPlantBinding.h"
#include "ProcessUIStateAdapter.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "HAL/PlatformTime.h"

void UProcessControlUI::BuildPressureControls(UVerticalBox* Panel)
{
    auto* W=Widget.Get();if(!W||!Panel)return;
    PressureControls=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),TEXT("PressureControls"));
    Panel->AddChildToVerticalBox(PressureControls)->SetPadding(FMargin(6,6));
    auto Text=[&](const TCHAR* Name){
        auto* T=W->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(),Name);
        auto Font=T->GetFont();Font.Size=15;T->SetFont(Font);T->SetColorAndOpacity(FLinearColor(.025f,.055f,.09f));T->SetAutoWrapText(true);
        return T;
    };
    PressureControls->AddChildToVerticalBox(Text(TEXT("HopperPressureRoute")));
    auto* Editors=W->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),TEXT("HopperPressureEditors"));
    PressureControls->AddChildToVerticalBox(Editors);
    Editors->AddChildToVerticalBox(Text(TEXT("PressureLabel")));
    Editors->AddChildToVerticalBox(Text(TEXT("PressureHelp")));
    auto* Row=W->WidgetTree->ConstructWidget<UHorizontalBox>();Editors->AddChildToVerticalBox(Row)->SetPadding(FMargin(0,4));
    auto* Input=W->WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(),TEXT("PressureInput"));
    auto InputStyle=Input->GetWidgetStyle();auto InputFont=InputStyle.TextStyle.Font;InputFont.Size=17;
    InputStyle.SetFont(InputFont);InputStyle.SetForegroundColor(FLinearColor(.025f,.055f,.09f));Input->SetWidgetStyle(InputStyle);
    Input->OnTextChanged.AddDynamic(this,&UProcessControlUI::EditHopperPressure);
    Input->SetHintText(FText::FromString(TEXT("목표 kPa(g)")));Row->AddChildToHorizontalBox(Input)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Apply=W->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(),TEXT("ApplyPressure"));
    auto* Caption=Text(TEXT("ApplyPressureText"));Caption->SetAutoWrapText(false);Caption->SetText(FText::FromString(TEXT("압력 적용")));Apply->AddChild(Caption);
    auto ButtonStyle=Apply->GetStyle();ButtonStyle.Normal=FSlateRoundedBoxBrush(FLinearColor(.76f,.88f,.94f),6.f);
    ButtonStyle.Hovered=FSlateRoundedBoxBrush(FLinearColor(.65f,.83f,.92f),6.f);ButtonStyle.Pressed=FSlateRoundedBoxBrush(FLinearColor(.54f,.74f,.86f),6.f);
    ButtonStyle.Disabled=FSlateRoundedBoxBrush(FLinearColor(.88f,.90f,.92f),6.f);ButtonStyle.NormalPadding=ButtonStyle.PressedPadding=FMargin(8,7);Apply->SetStyle(ButtonStyle);
    Row->AddChildToHorizontalBox(Apply)->SetPadding(FMargin(8,0));Apply->OnClicked.AddDynamic(this,&UProcessControlUI::ApplyPressure);
    // Text edits, Enter, selection, refresh and 2D/3D changes have no command delegate.
    Editors->AddChildToVerticalBox(Text(TEXT("ReceiverAirStatus")));
    auto* AirRow=W->WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),TEXT("ReceiverAirRow"));
    Editors->AddChildToVerticalBox(AirRow)->SetPadding(FMargin(0,4));
    for(bool Start:{true,false}){
        auto* Button=W->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(),Start?TEXT("ReceiverAirOn"):TEXT("ReceiverAirOff"));
        Button->SetStyle(ButtonStyle);
        auto* Title=Text(Start?TEXT("ReceiverAirOnText"):TEXT("ReceiverAirOffText"));
        Title->SetText(FText::FromString(Start?TEXT("배출 공압 시작"):TEXT("배출 공압 정지")));
        Button->AddChild(Title);AirRow->AddChildToHorizontalBox(Button)->SetPadding(FMargin(0,0,4,0));
        if(Start)Button->OnClicked.AddDynamic(this,&UProcessControlUI::StartReceiverAir);
        else Button->OnClicked.AddDynamic(this,&UProcessControlUI::StopReceiverAir);
    }
    Editors->AddChildToVerticalBox(Text(TEXT("ReceiverAirHelp")));
    Editors->AddChildToVerticalBox(Text(TEXT("PressureAvailability")))->SetPadding(FMargin(0,4));
    Editors->AddChildToVerticalBox(Text(TEXT("TransferPressureSummary")));
    Editors->AddChildToVerticalBox(Text(TEXT("PressureSummary")));
    Editors->AddChildToVerticalBox(Text(TEXT("PressureCommandStatus")));
    Editors->AddChildToVerticalBox(Text(TEXT("SupplyValvePressureSummary")))->SetPadding(FMargin(0,0,0,12));
}

void UProcessControlUI::EditHopperPressure(const FText& Text)
{
    if(!LoadingPressureEditor&&!PressureDraftEquipment.IsEmpty())
        HopperPressureDrafts.Add(PressureDraftEquipment,Text.ToString());
}

void UProcessControlUI::StartReceiverAir(){if(!Is3D()&&Selected()==TEXT("receiver"))Send(EProcessCommand::ReceiverDischargeAir,1);}
void UProcessControlUI::StopReceiverAir(){if(!Is3D()&&Selected()==TEXT("receiver"))Send(EProcessCommand::ReceiverDischargeAir,0);}

void UProcessControlUI::ApplyPressure()
{
    auto* W=Widget.Get();auto* Input=W?Cast<UEditableTextBox>(W->GetWidgetFromName(TEXT("PressureInput"))):nullptr;
    if(Is3D())return;
    double KPa=0;
    if(!Input||!ProcessDisplay::Parse(Input->GetText().ToString(),KPa)){Refresh();return;}
    auto* S=Service.Get();if(!S||Selected()!=PressureDraftEquipment)return;
    if(PressureDraftConnection!=S->State.Connection||PressureDraftEpoch!=S->State.Snapshot.Epoch||
       PressureDraftStop!=S->State.StopRequest||PressureDraftAutomatic!=S->AutoRun.State.Active){Refresh();return;}
    if(PressureDraftAutomatic){
        auto R=S->RequestStagePressure(FGuid::NewGuid(),PressureDraftEpoch,PressureDraftBatch,PressureDraftStage,PressureDraftSupplier,
            PressureDraftTransfer,PressureDraftEquipment,KPa*PlantControl::PaPerKPa);
        LocalError=R.Status==EProcessCommandStatus::Rejected?R.Message:FString();Refresh();return;
    }
    const auto Result=S->RequestForEpoch(FGuid::NewGuid(),PressureDraftEpoch,PressureDraftEquipment,EProcessCommand::Pressure,KPa*PlantControl::PaPerKPa);
    LocalError=Result.Status==EProcessCommandStatus::Rejected?Result.Message:FString();Refresh();
}

void UProcessControlUI::RefreshPressureControls()
{
    auto* W=Widget.Get();auto* S=Service.Get();if(!W||!S||!PressureControls)return;
    const auto& M=S->State;const auto& Snapshot=M.Snapshot;const FString Id=Selected();
    const int32 Target=PlantControl::PressureTarget(Id);const double Now=FPlatformTime::Seconds();
    auto State=UProcessUIStateAdapter::BuildEquipment(Id,M.Connected?&Snapshot:nullptr,Now);
    if(!M.Connected)State.RequestedPressurePa.Validity=State.AppliedPressurePa.Validity=EPlantValueValidity::SourceMissing;
    const bool Show=Target!=INDEX_NONE&&!Is3D();
    PressureControls->SetVisibility(Show?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
    if(!Show)return;
    if(auto* Route=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("HopperPressureRoute"))))
        Route->SetText(FText::FromString(ProcessOperatingReadout::HopperPressures(Id,M,S->AutoRun.State,S->AutoSettings,Now)));
    W->GetWidgetFromName(TEXT("HopperPressureEditors"))->SetVisibility(Snapshot.PressureControlEnabled?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
    if(!Snapshot.PressureControlEnabled)return;
    auto Label=[&](const TCHAR* Name,const FString& Value){if(auto* T=Cast<UTextBlock>(W->GetWidgetFromName(Name)))T->SetText(FText::FromString(Value));};
    auto Number=[](const FProcessStateValue& V){
        if(V.Validity==EPlantValueValidity::Valid&&FMath::IsFinite(V.Value))return ProcessDisplay::Number(V.Value/PlantControl::PaPerKPa)+TEXT(" kPa(g)");
        switch(V.Validity){case EPlantValueValidity::Stale:return FString(TEXT("갱신 중단"));case EPlantValueValidity::Error:return FString(TEXT("오류"));
        case EPlantValueValidity::SourceMissing:return FString(TEXT("미연결"));default:return FString(TEXT("확인 대기"));}
    };
    if(auto* Air=Cast<UTextBlock>(W->GetWidgetFromName(TEXT("ReceiverAirStatus")))){
        const bool Receiver=Id==TEXT("receiver")&&Snapshot.ReceiverAssistFitted;
        Air->SetVisibility(Id==TEXT("receiver")?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
        auto* Help=CastChecked<UTextBlock>(W->GetWidgetFromName(TEXT("ReceiverAirHelp")));
        const auto ControlsVisibility=Receiver?ESlateVisibility::Visible:ESlateVisibility::Collapsed;
        W->GetWidgetFromName(TEXT("ReceiverAirRow"))->SetVisibility(ControlsVisibility);
        Help->SetVisibility(ControlsVisibility);
        if(Id==TEXT("receiver")){
            const auto Discharge=ProcessOperatingReadout::ReceiverDischarge(Snapshot,M.Fresh(Now));
            FString Status=Discharge.Air;
            if(Discharge.FlowKnown){
                if(Snapshot.ReceiverDischargeFlowM3s==0)Status+=TEXT(" · ")+Discharge.Flow;
                Status+=FString::Printf(TEXT("\n진공 이젝터 %s · 상부 진공관 %s"),
                    Snapshot.ReceiverVacuumActive?TEXT("작동"):TEXT("정지"),Snapshot.ReceiverVacuumIsolated?TEXT("차단"):TEXT("미차단"));
            }
            Air->SetText(FText::FromString(Status));
        }
        if(Receiver){
            const auto Cmd=EProcessCommand::ReceiverDischargeAir;
            const FString Access=S->LocalOperatorReason();
            const FString StartReason=M.UnavailableReason(Id,Cmd,1,Now);
            W->GetWidgetFromName(TEXT("ReceiverAirOn"))->SetIsEnabled(Access.IsEmpty()&&StartReason.IsEmpty()&&!Snapshot.RequestedReceiverDischargeAir);
            W->GetWidgetFromName(TEXT("ReceiverAirOff"))->SetIsEnabled(Access.IsEmpty()&&M.UnavailableReason(Id,Cmd,0,Now).IsEmpty()&&(Snapshot.RequestedReceiverDischargeAir||Snapshot.ReceiverDischargeFlowM3s>0));
            Help->SetText(FText::FromString(Access.IsEmpty()?ProcessOperatingReadout::ManualStartGuide(M,S->AutoRun.State,Cmd,Now):Access));
        }
    }
    const int32 Supplier=ProcessPlantBinding::SupplierIndex(Id);
    if(auto* T=W->GetWidgetFromName(TEXT("SupplyValvePressureSummary")))T->SetVisibility(Supplier!=INDEX_NONE?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
    if(Supplier!=INDEX_NONE){
        const bool Fresh=M.Connected&&Snapshot.Validity==EPlantValueValidity::Valid&&Snapshot.Error.IsEmpty()&&Now>=Snapshot.PublishedWallSeconds&&Now-Snapshot.PublishedWallSeconds<=2.;
        const auto Pa=[](double Value){return ProcessDisplay::Number(Value/1000.);};
        FString Body=TEXT("밸브 앞뒤 구간 · 모델 추정값");
        const auto* V=Snapshot.SupplyValvePressures.IsValidIndex(Supplier)?&Snapshot.SupplyValvePressures[Supplier]:nullptr;
        if(Fresh&&V&&V->Valid&&(Snapshot.AppliedSupplierMask&(1<<Supplier))){
            Body+=TEXT("\n밸브 직전 압력  ")+Pa(V->BeforeGaugePa)+TEXT(" kPa(g)\n밸브 직후 압력  ")+Pa(V->AfterGaugePa)+TEXT(" kPa(g)\n밸브 앞뒤 구간 차압  ")+Pa(V->DifferencePa)+TEXT(" kPa");
            Body+=TEXT("\n모델 추정값 · 직전 − 직후 · 기존 구간 손실");
            Body+=FString::Printf(TEXT("\n위치: route %d / cell %d · z %.3f → %.3f m"),V->Route,V->GateCell,V->BeforeMetres.Z,V->AfterMetres.Z);
        }else Body+=TEXT("\n밸브 직전·직후 압력 / 밸브 앞뒤 구간 차압\n")+(Fresh&&V?V->Reason:FString(TEXT("최신 계산값 미확인 · 차압 미산출")));
        Label(TEXT("SupplyValvePressureSummary"),Body);
    }
    const auto& Auto=S->AutoRun.State;
    const FString Device=Supplier!=INDEX_NONE?FString::Printf(TEXT("공급 %c"),'A'+Supplier):Target==1?TEXT("WH-101"):TEXT("RH-201");
    Label(TEXT("PressureLabel"),Target==2?FString(TEXT("RH-201 수취호퍼 흡입 압력")):Device+TEXT(" 호퍼 압력"));
    Label(TEXT("PressureHelp"),FString(Target==2?TEXT("−1 kPa(g) = 모델의 최대 흡입 설정"):TEXT("공급·칭량 −1~+1 kPa(g)"))+
        TEXT(" · 0 kPa(g) = 대기압 · 적용 압력은 해석 경계 설정값"));
    auto* Input=Cast<UEditableTextBox>(W->GetWidgetFromName(TEXT("PressureInput")));
    const int64 Transfer=S->AutoRun.PressureTransferId(Snapshot);
    const FString Scope=FString::Printf(TEXT("%lld/%lld/%s/%s/%s/%lld"),M.Connection,Snapshot.Epoch,*M.StopRequest.ToString(),
        *Auto.RunId.ToString(),Auto.Active?*Auto.PressureStageToken.ToString():TEXT("manual"),Transfer);
    const bool ScopeChanged=PressureEditorScope!=Scope;
    if(ScopeChanged){HopperPressureDrafts.Reset();PressureEditorScope=Scope;}
    const bool Bind=ScopeChanged||PressureDraftEquipment!=Id||PressureDraftEpoch!=Snapshot.Epoch;
    PressureDraftStage=Auto.PressureStageToken;PressureDraftBatch=Auto.RunId;PressureDraftSupplier=Auto.ActiveSupplier;
    PressureDraftTransfer=Transfer;PressureDraftAutomatic=Auto.Active;
    PressureDraftEquipment=Id;PressureDraftEpoch=Snapshot.Epoch;PressureDraftConnection=M.Connection;PressureDraftStop=M.StopRequest;
    const auto* Draft=HopperPressureDrafts.Find(Id);
    if(Input&&(Bind||(!Draft&&!Input->HasKeyboardFocus()))){
        const FString Initial=Draft?*Draft:State.AppliedPressurePa.Validity==EPlantValueValidity::Valid?
            ProcessDisplay::Exact(State.AppliedPressurePa.Value/PlantControl::PaPerKPa):FString();
        if(Input->GetText().ToString()!=Initial){
            TGuardValue<bool> Guard(LoadingPressureEditor,true);
            Input->SetText(FText::FromString(Initial));
        }
    }
    double Edited=0;
    const bool Valid=Input&&ProcessDisplay::Parse(Input->GetText().ToString(),Edited)&&Edited>=-1&&Edited<=(Target==2?0:1);
    FString Reason=Auto.Active?S->AutoRun.PressureUnavailable(M,Now,Id):M.UnavailableReason(Id,EProcessCommand::Pressure,Valid?Edited*PlantControl::PaPerKPa:0,Now);
    if(S->WebOwnsControl())Reason=S->LocalOperatorReason();
    const bool CanEdit=M.Connected&&!M.IsStopping()&&(!Auto.Active||Reason.IsEmpty());
    if(Reason.IsEmpty()&&!Valid)Reason=TEXT("표시된 범위 안의 숫자를 입력하세요.");
    const bool Current=M.Fresh(Now)&&Snapshot.Error.IsEmpty()&&State.AppliedPressurePa.Validity==EPlantValueValidity::Valid;
    FString Summary=Current?TEXT("현재 적용 ")+Number(State.AppliedPressurePa):FString(TEXT("압력 적용 미확인"));
    if(Current&&State.AppliedPressurePa.Value==0)Summary+=TEXT(" · 대기압");
    if(Draft&&Valid&&(!Current||Edited*PlantControl::PaPerKPa!=State.AppliedPressurePa.Value))
        Summary+=FString(TEXT("\n적용 대기 "))+(Edited>0?TEXT("+"):TEXT(""))+ProcessDisplay::Number(Edited)+TEXT(" kPa(g)");
    Summary+=TEXT("\n요청 설정 ")+Number(State.RequestedPressurePa);
    Label(TEXT("PressureSummary"),Summary);
    Label(TEXT("PressureAvailability"),Reason.IsEmpty()?(Auto.Active?S->AutoRun.PressureSection()+TEXT(" · 이번 구간에만 적용"):Device+TEXT("에만 적용 · 압력 적용을 누르세요.")):Reason);
    if(auto* T=W->GetWidgetFromName(TEXT("TransferPressureSummary")))T->SetVisibility(Auto.Active?ESlateVisibility::Visible:ESlateVisibility::Collapsed);
    if(Auto.Active){
        const bool Participant=S->AutoRun.PressureParticipant(Id);
        FString Body=S->AutoRun.PressureSection()+TEXT(" · ")+(Target==2?FString(TEXT("RH-201 수취호퍼 흡입 압력")):Device+TEXT(" 압력"));
        if(Participant){
            Body+=TEXT("\n레시피 기준  ")+ProcessDisplay::Number(S->AutoRun.StageBaseline()[Target]/1000.)+TEXT(" kPa(g)");
            if(const auto* Request=S->AutoRun.LatestStagePressure(M,Id))
                Body+=TEXT("\n접수된 압력  ")+ProcessDisplay::Number(Request->Value/1000.)+TEXT(" kPa(g) · ")+FProcessControlMachine::StatusText(Request->Status);

        }
        Label(TEXT("TransferPressureSummary"),Body);
    }
    if(Input)Input->SetIsEnabled(CanEdit);
    if(auto* B=Cast<UButton>(W->GetWidgetFromName(TEXT("ApplyPressure")))){B->SetIsEnabled(Reason.IsEmpty());B->SetToolTipText(FText::FromString(Reason));}
    const auto* Latest=Auto.Active?S->AutoRun.LatestStagePressure(M,Id):M.LatestManualPressure(Id);
    FString CommandStatus;
    if(Latest&&State.AppliedPressurePa.Validity!=EPlantValueValidity::Valid&&Latest->Status==EProcessCommandStatus::Applied)
        CommandStatus=TEXT("이전 요청 응답 수신 · 현재 적용값 미확인");
    else if(Latest){
        CommandStatus=TEXT("요청 ")+ProcessDisplay::Number(Latest->Value/PlantControl::PaPerKPa)+TEXT(" kPa(g) · ")+
            (Latest->IsPending()?FString(TEXT("적용 확인 중")):FProcessControlMachine::StatusText(Latest->Status));
        if(!Latest->Message.IsEmpty())CommandStatus+=TEXT(" · ")+Latest->Message;
    }
    Label(TEXT("PressureCommandStatus"),CommandStatus);
    if(auto* T=W->GetWidgetFromName(TEXT("PressureCommandStatus")))T->SetToolTipText(FText::FromString(Latest?
        FString::Printf(TEXT("RequestId %s\n초기화 %lld · 연결 %lld · 요청 제어 번호 %lld\n작업자 압력 적용 번호 %lld"),
            *Latest->RequestId.ToString(),Latest->Epoch,Latest->Connection,Latest->Revision,Snapshot.PressureAppliedRevision):FString()));
}
