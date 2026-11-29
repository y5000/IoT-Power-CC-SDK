unit MainForm;

interface

uses Windows, Messages, SysUtils, Classes, SyncObjs, Math, Forms, Controls, StdCtrls,
  ExtCtrls, ComCtrls, Graphics, Dialogs, CCWinUSB;

type
  TBucket = record
    Time, Voltage, VoltageMin, VoltageMax: Double;
    Current, CurrentMin, CurrentMax: Double;
    PositiveVoltageMin, PositiveCurrentMin: Double;
  end;

  TPacketMean = record
    Time, Voltage, Current, Power: Double;
  end;

  TSampleStore = class
  public
    Lock: TCriticalSection;
    Items: array[0..6199] of TBucket;
    Head, Count: Integer;
    Means: array[0..999] of TPacketMean;
    MeanHead, MeanCount: Integer;
    PeakVoltageMin, PeakVoltageMax, PeakCurrentMin, PeakCurrentMax: Double;
    Voltage, Current, Power: Double;
    Packets, Missing, Duplicate, Reverse: Cardinal;
    Status: string;
    Pps: TCCPpsInfo;
    PpsValid: Boolean;
    PpsStatus, PdStatus: string;
    PendingCommand: Integer; // 1 query, 2 PPS set, 3 PD on, 4 PD off
    PendingVoltage, PendingCurrent: Word;
    ControlBusy: Boolean;
    Running: Boolean;
    constructor Create;
    destructor Destroy; override;
    procedure Reset(const DeviceID: string);
    procedure Add(const Item: TBucket);
    procedure AddMean(const Item: TPacketMean);
  end;

  TSamplerThread = class(TThread)
  private
    FStore: TSampleStore;
    FDeviceID: string;
  protected
    procedure Execute; override;
  public
    constructor Create(Store: TSampleStore; const DeviceID: string);
  end;

  TChartSurface = class(TCustomControl)
  private
    FOnDraw: TNotifyEvent;
  protected
    procedure Paint; override;
    procedure WMEraseBkgnd(var Msg: TWMEraseBkgnd); message WM_ERASEBKGND;
  public
    constructor Create(AOwner: TComponent); override;
    property Canvas;
    property OnDraw: TNotifyEvent read FOnDraw write FOnDraw;
  end;

  TMainWindow = class(TForm)
  private
    FStore: TSampleStore;
    FWorker: TSamplerThread;
    FTimer: TTimer;
    FToolbar, FChartPanel, FControlsPanel: TPanel;
    FSidebar: TScrollBox;
    FDevice, FDisplayMode, FAxisMode: TComboBox;
    FWindowSlider, FRefreshSlider: TTrackBar;
    FWindowCaption, FRefreshCaption: TLabel;
    FRefresh, FConnect, FDisconnect, FAxisEdit: TButton;
    FPdOn, FPdOff, FPpsQuery, FPpsApply: TButton;
    FPpsVoltage, FPpsCurrent: TEdit;
    FPdLabel, FPpsLabel, FPpsRange: TLabel;
    FStatus, FCounts: TStaticText;
    FVLabel, FCLabel, FPLabel: TLabel;
    FVoltage, FCurrent, FPower: TLabel;
    FChart: TChartSurface;
    FBuffer: TBitmap;
    FLastChartPackets: Cardinal;
    FLastChartWindow: Integer;
    FVoltageSmall, FPowerSmall, FCurrentLarge: Boolean;
    FPreviousAxisMode: Integer;
    FManualCurrentMin, FManualCurrentMax: Double;
    FManualVoltageMin, FManualVoltageMax: Double;
    FLastCurrentMin, FLastCurrentMax: Double;
    FLastVoltageMin, FLastVoltageMax: Double;
    FHasChartScale, FManualFromWheel: Boolean;
    procedure RefreshClick(Sender: TObject);
    procedure ConnectClick(Sender: TObject);
    procedure DisconnectClick(Sender: TObject);
    procedure Tick(Sender: TObject);
    procedure PaintChart(Sender: TObject);
    procedure WindowSliderChange(Sender: TObject);
    procedure RefreshSliderChange(Sender: TObject);
    procedure DisplayModeChange(Sender: TObject);
    procedure AxisModeChange(Sender: TObject);
    procedure AxisEditClick(Sender: TObject);
    procedure PdOnClick(Sender: TObject);
    procedure PdOffClick(Sender: TObject);
    procedure PpsQueryClick(Sender: TObject);
    procedure PpsApplyClick(Sender: TObject);
    procedure QueueControl(Command: Integer; VoltageMv, CurrentMa: Word);
    procedure ChartMouseWheel(Sender: TObject; Shift: TShiftState;
      WheelDelta: Integer; MousePos: TPoint; var Handled: Boolean);
    procedure ResizeWindow(Sender: TObject);
    procedure Closing(Sender: TObject; var Action: TCloseAction);
    function ShowValue(Value: Double; Kind: Integer): string;
    function WindowSeconds: Integer;
    function DisplaySeconds: Integer;
    function ReadRange(const Prompt: string; var LowValue, HighValue: Double): Boolean;
    function EditManualAxis: Boolean;
  public
    constructor Create(AOwner: TComponent); override;
    destructor Destroy; override;
  end;

var MainWindow: TMainWindow;

implementation

const
  VoltagePlotColor = $00B47309;
  CurrentPlotColor = $006C9400;
  CurrentRangeColor = $00C5DEC0;

constructor TChartSurface.Create(AOwner: TComponent);
begin
  inherited Create(AOwner);
  ControlStyle := ControlStyle + [csOpaque];
  DoubleBuffered := True;
end;

procedure TChartSurface.Paint;
begin
  if Assigned(FOnDraw) then FOnDraw(Self);
end;

procedure TChartSurface.WMEraseBkgnd(var Msg: TWMEraseBkgnd);
begin
  // Paint always covers the complete client area from the off-screen bitmap.
  Msg.Result := 1;
end;

constructor TSampleStore.Create;
begin
  inherited Create;
  Lock := TCriticalSection.Create;
  Status := 'Waiting for device';
end;

destructor TSampleStore.Destroy;
begin
  Lock.Free;
  inherited Destroy;
end;

procedure TSampleStore.Reset(const DeviceID: string);
begin
  Lock.Enter;
  try
    Head := 0; Count := 0; MeanHead := 0; MeanCount := 0;
    PeakVoltageMin := 1.0E30; PeakCurrentMin := 1.0E30;
    PeakVoltageMax := -1.0E30; PeakCurrentMax := -1.0E30;
    Voltage := 0; Current := 0; Power := 0;
    Packets := 0; Missing := 0; Duplicate := 0; Reverse := 0;
    FillChar(Pps, SizeOf(Pps), 0); PpsValid := False;
    PpsStatus := 'Connect to query PPS'; PdStatus := 'PD status pending';
    PendingCommand := 0; PendingVoltage := 0; PendingCurrent := 0;
    ControlBusy := False;
    Status := 'Connecting ' + DeviceID;
    Running := True;
  finally Lock.Leave; end;
end;

procedure TSampleStore.Add(const Item: TBucket);
begin
  Items[Head] := Item;
  Head := (Head + 1) mod 6200;
  if Count < 6200 then Inc(Count);
  PeakVoltageMin := Min(PeakVoltageMin, Item.VoltageMin);
  PeakVoltageMax := Max(PeakVoltageMax, Item.VoltageMax);
  PeakCurrentMin := Min(PeakCurrentMin, Item.CurrentMin);
  PeakCurrentMax := Max(PeakCurrentMax, Item.CurrentMax);
end;

procedure TSampleStore.AddMean(const Item: TPacketMean);
begin
  Means[MeanHead] := Item;
  MeanHead := (MeanHead + 1) mod 1000;
  if MeanCount < 1000 then Inc(MeanCount);
end;

constructor TSamplerThread.Create(Store: TSampleStore; const DeviceID: string);
begin
  inherited Create(True);
  FreeOnTerminate := False;
  FStore := Store;
  FDeviceID := DeviceID;
  Resume;
end;

procedure TSamplerThread.Execute;
var Device: TCCDevice; Frame: TCCSampleFrame; Buckets: array[0..7] of TBucket;
    Mean: TPacketMean;
    HasPrevious: Boolean; Previous, Delta, Gap, Offset: Cardinal;
    SampleOffset: Int64; I, B, N, Command, ActiveCommand, Reconnects: Integer;
    CommandVoltage, CommandCurrent, TargetVoltage: Word;
    StartedAt, LastRetry, LastPpsQuery, CommandAt: Cardinal;
    QueriedPps, HasSample, GotFrame, TargetPdOn, GotSetReply: Boolean;
    V, C, P, VSum, CSum, PSum: Double;
begin
  Device := TCCDevice.Create;
  HasPrevious := False; Previous := 0; SampleOffset := 0;
  try
    try
      Device.Open(FDeviceID);
      StartedAt := GetTickCount; LastRetry := StartedAt;
      LastPpsQuery := StartedAt; CommandAt := 0;
      QueriedPps := False; HasSample := False; Reconnects := 0;
      ActiveCommand := 0; TargetVoltage := 0; GotSetReply := False;
      FStore.Lock.Enter;
      try FStore.Status := 'Connected; waiting for samples ' + FDeviceID;
      finally FStore.Lock.Leave; end;
      while not Terminated do
      begin
        FStore.Lock.Enter;
        try
          Command := FStore.PendingCommand;
          CommandVoltage := FStore.PendingVoltage;
          CommandCurrent := FStore.PendingCurrent;
          FStore.PendingCommand := 0;
        finally FStore.Lock.Leave; end;
        if Command <> 0 then
        begin
          case Command of
            1: Device.QueryPps;
            2: Device.SetPps(CommandVoltage, CommandCurrent);
            3: Device.SetPdEnabled(True);
            4: Device.SetPdEnabled(False);
          end;
          if Command <> 1 then
          begin
            ActiveCommand := Command;
            CommandAt := GetTickCount;
            GotSetReply := False;
            if Command = 2 then TargetVoltage := CommandVoltage;
            TargetPdOn := Command = 3;
            FStore.Lock.Enter;
            try
              if Command = 2 then FStore.PpsStatus := 'PPS request sent; waiting for reply'
              else FStore.PdStatus := 'PD request sent; checking device state';
            finally FStore.Lock.Leave; end;
          end;
        end;
        GotFrame := Device.ReadNext(Frame);
        if Device.Calibrated and not QueriedPps then
        begin
          Device.QueryPps;
          QueriedPps := True;
          LastPpsQuery := GetTickCount;
        end;
        if Device.TakeSetReply then
        begin
          GotSetReply := True;
          Device.QueryPps;
          LastPpsQuery := GetTickCount;
          FStore.Lock.Enter;
          try
            if ActiveCommand = 2 then
              FStore.PpsStatus := 'Device replied; checking measured voltage';
          finally FStore.Lock.Leave; end;
        end;
        if Device.TakePpsReply then
        begin
          FStore.Lock.Enter;
          try
            FStore.Pps := Device.Pps;
            FStore.PpsValid := True;
            if CommandAt <> 0 then
            begin
              if (ActiveCommand = 3) or (ActiveCommand = 4) then
              begin
                if Device.Pps.OnState = TargetPdOn then
                begin
                  if TargetPdOn then FStore.PdStatus := 'PD on (device reply)'
                  else FStore.PdStatus := 'PD off (device reply)';
                  CommandAt := 0; ActiveCommand := 0;
                  FStore.ControlBusy := False;
                end;
              end;
            end else if Device.Pps.OnState then FStore.PdStatus := 'PD on (device reply)'
            else FStore.PdStatus := 'PD off (device reply)';
            if ActiveCommand <> 2 then
              if Device.Pps.Supported then FStore.PpsStatus := 'PPS capability received'
              else FStore.PpsStatus := 'PPS support not reported';
          finally FStore.Lock.Leave; end;
        end;
        if not HasSample then
        begin
          if GetTickCount - LastRetry >= 3000 then
          begin Device.QueryStatus; LastRetry := GetTickCount; end;
          if GetTickCount - StartedAt >= 9000 then
          begin
            if Reconnects >= 2 then
              raise Exception.Create('No samples after 3 connection attempts');
            Inc(Reconnects);
            FStore.Lock.Enter;
            try
              FStore.Status := Format('No samples; auto reconnect %d/2', [Reconnects]);
              FStore.PpsValid := False;
              FStore.PdStatus := 'PD status pending';
            finally FStore.Lock.Leave; end;
            Device.Close; Sleep(200);
            if Terminated then Break;
            Device.Open(FDeviceID);
            StartedAt := GetTickCount; LastRetry := StartedAt;
            QueriedPps := False; LastPpsQuery := StartedAt;
            Continue;
          end;
        end;
        if (CommandAt <> 0) and (GetTickCount - CommandAt >= 4000) then
        begin
          FStore.Lock.Enter;
          try
            FStore.ControlBusy := False;
            if ActiveCommand = 2 then
              FStore.PpsStatus := 'PPS voltage not confirmed in time'
            else FStore.PdStatus := 'PD state not confirmed in time';
          finally FStore.Lock.Leave; end;
          CommandAt := 0; ActiveCommand := 0;
        end;
        if ((ActiveCommand = 3) or (ActiveCommand = 4)) and
           (GetTickCount - LastPpsQuery >= 1000) then
        begin
          Device.QueryPps;
          LastPpsQuery := GetTickCount;
        end;
        if HasSample and (GetTickCount - LastPpsQuery >= 5000) then
        begin Device.QueryPps; LastPpsQuery := GetTickCount; end;
        if not GotFrame then Continue;
        if not HasSample then
        begin
          HasSample := True;
          FStore.Lock.Enter;
          try FStore.Status := Format('Sampling %s (auto reconnect %d)',
              [FDeviceID, Reconnects]);
          finally FStore.Lock.Leave; end;
        end;
        Gap := 0;
        if HasPrevious then
        begin
          Delta := Frame.PacketID - Previous;
          if Delta = 0 then
          begin
            FStore.Lock.Enter;
            try Inc(FStore.Duplicate); finally FStore.Lock.Leave; end;
          end else if Delta < $80000000 then Gap := Delta - 1
          else begin
            FStore.Lock.Enter;
            try Inc(FStore.Reverse); finally FStore.Lock.Leave; end;
          end;
        end;
        Previous := Frame.PacketID; HasPrevious := True;
        Offset := Gap;
        if Offset > 1000 then Offset := 1000;
        SampleOffset := SampleOffset + Int64(Offset) * CCPointCount;
        VSum := 0; CSum := 0; PSum := 0;
        for B := 0 to 7 do
        begin
          Buckets[B].Time := (SampleOffset + B * 100 + 50) / 10000.0;
          Buckets[B].Voltage := 0; Buckets[B].Current := 0;
          Buckets[B].VoltageMin := 1.0E30; Buckets[B].CurrentMin := 1.0E30;
          Buckets[B].PositiveVoltageMin := 1.0E30;
          Buckets[B].PositiveCurrentMin := 1.0E30;
          Buckets[B].VoltageMax := -1.0E30; Buckets[B].CurrentMax := -1.0E30;
          for N := 0 to 99 do
          begin
            I := B * 100 + N;
            V := Frame.Voltage[I]; C := Frame.Current[I]; P := V * C;
            VSum := VSum + V; CSum := CSum + C; PSum := PSum + P;
            Buckets[B].Voltage := Buckets[B].Voltage + V;
            Buckets[B].Current := Buckets[B].Current + C;
            Buckets[B].VoltageMin := Min(Buckets[B].VoltageMin, V);
            Buckets[B].VoltageMax := Max(Buckets[B].VoltageMax, V);
            Buckets[B].CurrentMin := Min(Buckets[B].CurrentMin, C);
            Buckets[B].CurrentMax := Max(Buckets[B].CurrentMax, C);
            if V > 0 then Buckets[B].PositiveVoltageMin :=
              Min(Buckets[B].PositiveVoltageMin, V);
            if C > 0 then Buckets[B].PositiveCurrentMin :=
              Min(Buckets[B].PositiveCurrentMin, C);
          end;
          Buckets[B].Voltage := Buckets[B].Voltage / 100;
          Buckets[B].Current := Buckets[B].Current / 100;
        end;
        Inc(SampleOffset, CCPointCount);
        FStore.Lock.Enter;
        try
          for B := 0 to 7 do FStore.Add(Buckets[B]);
          Mean.Time := (SampleOffset - CCPointCount / 2) / 10000.0;
          Mean.Voltage := VSum / CCPointCount;
          Mean.Current := CSum / CCPointCount;
          Mean.Power := PSum / CCPointCount;
          FStore.AddMean(Mean);
          FStore.Voltage := Mean.Voltage;
          FStore.Current := Mean.Current;
          FStore.Power := Mean.Power;
          Inc(FStore.Packets);
          Inc(FStore.Missing, Gap);
          if (ActiveCommand = 2) and
             (GetTickCount - CommandAt >= 1200) then
          begin
            if Abs(Mean.Voltage - TargetVoltage / 1000.0) <=
               Max(0.5, TargetVoltage / 12500.0) then
            begin
              if GotSetReply then
                FStore.PpsStatus := Format('Device replied; measured %.3f V', [Mean.Voltage])
              else FStore.PpsStatus := Format('No set reply; measured %.3f V', [Mean.Voltage]);
            end else FStore.PpsStatus := Format('Target not reached: %.3f V', [Mean.Voltage]);
            ActiveCommand := 0; CommandAt := 0;
            FStore.ControlBusy := False;
          end;
        finally FStore.Lock.Leave; end;
      end;
    except
      on E: Exception do
      begin
        FStore.Lock.Enter;
        try FStore.Status := 'Error: ' + E.Message;
        finally FStore.Lock.Leave; end;
      end;
    end;
  finally
    Device.Free;
    FStore.Lock.Enter;
    try
      FStore.Running := False;
      if Copy(FStore.Status, 1, 8) = 'Sampling' then
        FStore.Status := 'Disconnected ' + FDeviceID;
    finally FStore.Lock.Leave; end;
  end;
end;

function MakeLabel(Parent: TWinControl; const Caption: string; X, Y: Integer;
  Size: Integer; Color: TColor): TLabel;
begin
  Result := TLabel.Create(Parent);
  Result.Parent := Parent;
  Result.Left := X; Result.Top := Y;
  Result.Caption := Caption;
  Result.Font.Name := 'Segoe UI';
  Result.Font.Size := Size;
  Result.Font.Color := Color;
end;

constructor TMainWindow.Create(AOwner: TComponent);
begin
  inherited CreateNew(AOwner);
  Caption := 'IoT Power CC - Delphi 7 direct WinUSB';
  Width := 1150; Height := 720;
  Constraints.MinWidth := 920; Constraints.MinHeight := 430;
  Position := poScreenCenter;
  Color := $00F7F4F0;
  Font.Name := 'Segoe UI'; Font.Size := 10;
  DoubleBuffered := True;
  FStore := TSampleStore.Create;

  FToolbar := TPanel.Create(Self); FToolbar.Parent := Self;
  FToolbar.Align := alTop; FToolbar.Height := 72;
  FToolbar.BevelOuter := bvNone; FToolbar.Color := $00F6EDE2;
  MakeLabel(FToolbar, 'IoT Power CC   /   Delphi 7', 16, 10, 15, $00604420);
  MakeLabel(FToolbar, 'Device', 16, 47, 9, clBlack);
  FDevice := TComboBox.Create(Self); FDevice.Parent := FToolbar;
  FDevice.Style := csDropDownList; FDevice.SetBounds(70, 42, 180, 23);
  FRefresh := TButton.Create(Self); FRefresh.Parent := FToolbar;
  FRefresh.Caption := 'Refresh'; FRefresh.SetBounds(260, 41, 78, 25);
  FRefresh.OnClick := RefreshClick;
  FConnect := TButton.Create(Self); FConnect.Parent := FToolbar;
  FConnect.Caption := 'Connect'; FConnect.SetBounds(346, 41, 86, 25);
  FConnect.OnClick := ConnectClick;
  FDisconnect := TButton.Create(Self); FDisconnect.Parent := FToolbar;
  FDisconnect.Caption := 'Disconnect'; FDisconnect.SetBounds(440, 41, 92, 25);
  FDisconnect.OnClick := DisconnectClick;
  MakeLabel(FToolbar, 'Y axis', 553, 13, 9, clBlack);
  FAxisMode := TComboBox.Create(Self); FAxisMode.Parent := FToolbar;
  FAxisMode.Style := csDropDownList; FAxisMode.SetBounds(610, 8, 190, 23);
  FAxisMode.Items.Add('Auto');
  FAxisMode.Items.Add('Session peaks');
  FAxisMode.Items.Add('Logarithmic');
  FAxisMode.Items.Add('Manual fixed...');
  FAxisMode.ItemIndex := 0;
  FPreviousAxisMode := 0;
  FManualCurrentMin := 0; FManualCurrentMax := 2;
  FManualVoltageMin := 0; FManualVoltageMax := 6;
  FAxisMode.OnChange := AxisModeChange;
  FAxisEdit := TButton.Create(Self); FAxisEdit.Parent := FToolbar;
  FAxisEdit.Caption := 'Set range'; FAxisEdit.SetBounds(810, 7, 84, 25);
  FAxisEdit.Enabled := False; FAxisEdit.OnClick := AxisEditClick;
  FSidebar := TScrollBox.Create(Self); FSidebar.Parent := Self;
  FSidebar.Align := alLeft; FSidebar.Width := 290;
  FSidebar.BorderStyle := bsNone; FSidebar.Color := clWhite;
  MakeLabel(FSidebar, 'Display', 16, 18, 9, clGray);
  FDisplayMode := TComboBox.Create(Self); FDisplayMode.Parent := FSidebar;
  FDisplayMode.Style := csDropDownList;
  FDisplayMode.SetBounds(84, 12, 149, 23);
  FDisplayMode.Items.Add('Instant');
  FDisplayMode.Items.Add('1 s average');
  FDisplayMode.Items.Add('1 min average');
  FDisplayMode.Items.Add('5 s average');
  FDisplayMode.Items.Add('10 s average');
  FDisplayMode.Items.Add('30 s average');
  FDisplayMode.ItemIndex := 0;
  FDisplayMode.OnChange := DisplayModeChange;
  FVLabel := MakeLabel(FSidebar, 'Voltage', 16, 64, 10, clGray);
  FVoltage := MakeLabel(FSidebar, '-- V', 16, 90, 22, VoltagePlotColor);
  FCLabel := MakeLabel(FSidebar, 'Current', 16, 154, 10, clGray);
  FCurrent := MakeLabel(FSidebar, '-- mA', 16, 180, 22, CurrentPlotColor);
  FPLabel := MakeLabel(FSidebar, 'Power', 16, 244, 10, clGray);
  FPower := MakeLabel(FSidebar, '-- W', 16, 270, 22, $000C79B2);
  MakeLabel(FSidebar, 'Power is not plotted.', 16, 348, 9, clGray);
  MakeLabel(FSidebar, 'Direct WinUSB; no vendor DLL.', 16, 374, 9, clGray);
  MakeLabel(FSidebar, 'PD switch', 16, 416, 12, clBlack);
  FPdLabel := MakeLabel(FSidebar, 'PD status pending', 16, 444, 9, clGray);
  FPdOn := TButton.Create(Self); FPdOn.Parent := FSidebar;
  FPdOn.Caption := 'PD on'; FPdOn.SetBounds(16, 470, 120, 28);
  FPdOn.OnClick := PdOnClick;
  FPdOff := TButton.Create(Self); FPdOff.Parent := FSidebar;
  FPdOff.Caption := 'PD off'; FPdOff.SetBounds(146, 470, 120, 28);
  FPdOff.OnClick := PdOffClick;
  MakeLabel(FSidebar, 'PPS control', 16, 510, 12, clBlack);
  MakeLabel(FSidebar, 'Voltage mV', 16, 543, 9, clGray);
  FPpsVoltage := TEdit.Create(Self); FPpsVoltage.Parent := FSidebar;
  FPpsVoltage.SetBounds(112, 538, 120, 24); FPpsVoltage.Text := '5000';
  MakeLabel(FSidebar, 'Current mA', 16, 575, 9, clGray);
  FPpsCurrent := TEdit.Create(Self); FPpsCurrent.Parent := FSidebar;
  FPpsCurrent.SetBounds(112, 570, 120, 24); FPpsCurrent.Text := '200';
  FPpsQuery := TButton.Create(Self); FPpsQuery.Parent := FSidebar;
  FPpsQuery.Caption := 'Query PPS'; FPpsQuery.SetBounds(16, 607, 112, 28);
  FPpsQuery.OnClick := PpsQueryClick;
  FPpsApply := TButton.Create(Self); FPpsApply.Parent := FSidebar;
  FPpsApply.Caption := 'Apply PPS'; FPpsApply.SetBounds(140, 607, 126, 28);
  FPpsApply.OnClick := PpsApplyClick;
  FPpsRange := MakeLabel(FSidebar, 'PPS range pending', 16, 646, 9, clGray);
  FPpsLabel := MakeLabel(FSidebar, 'Connect to query PPS', 16, 677, 9, clGray);
  FSidebar.VertScrollBar.Range := 735;

  FChartPanel := TPanel.Create(Self); FChartPanel.Parent := Self;
  FChartPanel.Align := alClient; FChartPanel.BevelOuter := bvNone;
  FChartPanel.Color := clWhite;
  FControlsPanel := TPanel.Create(Self); FControlsPanel.Parent := FChartPanel;
  FControlsPanel.Align := alBottom; FControlsPanel.Height := 96;
  FControlsPanel.BevelOuter := bvNone; FControlsPanel.Color := clWhite;
  FWindowCaption := MakeLabel(FControlsPanel, 'Window: 60 s', 18, 11, 9, clGray);
  FWindowSlider := TTrackBar.Create(Self); FWindowSlider.Parent := FControlsPanel;
  FWindowSlider.SetBounds(170, 2, 550, 40);
  FWindowSlider.Min := 10; FWindowSlider.Max := 60;
  FWindowSlider.Position := 60; FWindowSlider.Frequency := 10;
  FRefreshCaption := MakeLabel(FControlsPanel, 'Refresh: 10 Hz', 18, 56, 9, clGray);
  FRefreshSlider := TTrackBar.Create(Self); FRefreshSlider.Parent := FControlsPanel;
  FRefreshSlider.SetBounds(170, 47, 550, 40);
  FRefreshSlider.Min := 1; FRefreshSlider.Max := 20;
  FRefreshSlider.Position := 10; FRefreshSlider.Frequency := 2;
  FStatus := TStaticText.Create(Self); FStatus.Parent := FChartPanel;
  FStatus.SetBounds(18, 12, 620, 21);
  FStatus.Font.Name := 'Segoe UI'; FStatus.Font.Size := 10;
  FStatus.Font.Color := $005D7330;
  FStatus.Caption := 'Waiting for device';
  FCounts := TStaticText.Create(Self); FCounts.Parent := FChartPanel;
  FCounts.SetBounds(18, 36, 620, 19);
  FCounts.Font.Name := 'Segoe UI'; FCounts.Font.Size := 9;
  FCounts.Font.Color := clGray;
  FCounts.Caption := 'Packets 0 / Missing 0 / Duplicate 0 / Reverse 0';
  FBuffer := TBitmap.Create;
  FBuffer.PixelFormat := pf24bit;
  FLastChartPackets := High(Cardinal);
  FLastChartWindow := -1;
  FChart := TChartSurface.Create(Self); FChart.Parent := FChartPanel;
  FChart.SetBounds(10, 62, FChartPanel.Width - 20,
    FChartPanel.Height - FControlsPanel.Height - 72);
  FChart.OnDraw := PaintChart;
  FChart.OnMouseWheel := ChartMouseWheel;

  FTimer := TTimer.Create(Self); FTimer.Interval := 100;
  FTimer.OnTimer := Tick; FTimer.Enabled := True;
  FWindowSlider.OnChange := WindowSliderChange;
  FRefreshSlider.OnChange := RefreshSliderChange;
  OnResize := ResizeWindow;
  OnMouseWheel := ChartMouseWheel;
  OnClose := Closing;
  RefreshClick(nil);
end;

destructor TMainWindow.Destroy;
begin
  FTimer.Enabled := False;
  if FWorker <> nil then
  begin FWorker.Terminate; FWorker.WaitFor; FreeAndNil(FWorker); end;
  FBuffer.Free;
  FStore.Free;
  inherited Destroy;
end;

procedure TMainWindow.Closing(Sender: TObject; var Action: TCloseAction);
begin
  if FWorker <> nil then FWorker.Terminate;
end;

procedure TMainWindow.ResizeWindow(Sender: TObject);
begin
  if FChart <> nil then
    FChart.SetBounds(10, 62, Max(100, FChartPanel.ClientWidth - 20),
      Max(100, FChartPanel.ClientHeight - FControlsPanel.Height - 72));
  if FWindowSlider <> nil then
  begin
    FWindowSlider.Width := Max(100, FControlsPanel.ClientWidth - 188);
    FRefreshSlider.Width := FWindowSlider.Width;
  end;
end;

function TMainWindow.WindowSeconds: Integer;
begin
  Result := FWindowSlider.Position;
end;

function TMainWindow.DisplaySeconds: Integer;
begin
  case FDisplayMode.ItemIndex of
    1: Result := 1;
    2: Result := 60;
    3: Result := 5;
    4: Result := 10;
    5: Result := 30;
  else Result := 0;
  end;
end;

function TMainWindow.ReadRange(const Prompt: string;
  var LowValue, HighValue: Double): Boolean;
var S: string; Sep: Integer; NewLow, NewHigh: Double;
begin
  S := FloatToStr(LowValue) + ';' + FloatToStr(HighValue);
  Result := InputQuery('Manual Y axis', Prompt + ' (min;max)', S);
  if not Result then Exit;
  Sep := Pos(';', S);
  Result := (Sep > 0) and
    TryStrToFloat(Trim(Copy(S, 1, Sep - 1)), NewLow) and
    TryStrToFloat(Trim(Copy(S, Sep + 1, MaxInt)), NewHigh);
  if Result then Result := (NewHigh > NewLow) and
    (Abs(NewLow) < 1.0E20) and (Abs(NewHigh) < 1.0E20);
  if not Result then
    MessageDlg('Enter two finite numbers separated by ; with max > min.',
      mtError, [mbOK], 0)
  else begin
    LowValue := NewLow;
    HighValue := NewHigh;
  end;
end;

procedure TMainWindow.DisplayModeChange(Sender: TObject);
begin
  Tick(nil);
end;

procedure TMainWindow.AxisModeChange(Sender: TObject);
begin
  if (FAxisMode.ItemIndex = 3) and not FManualFromWheel and
     not EditManualAxis then
  begin
    FAxisMode.ItemIndex := FPreviousAxisMode;
    Exit;
  end;
  FPreviousAxisMode := FAxisMode.ItemIndex;
  FAxisEdit.Enabled := FAxisMode.ItemIndex = 3;
  FChart.Invalidate;
end;

function TMainWindow.EditManualAxis: Boolean;
var CMin, CMax, VMin, VMax: Double;
begin
  CMin := FManualCurrentMin; CMax := FManualCurrentMax;
  VMin := FManualVoltageMin; VMax := FManualVoltageMax;
  Result := ReadRange('Current in A', CMin, CMax) and
    ReadRange('Voltage in V', VMin, VMax);
  if Result then
  begin
    FManualCurrentMin := CMin; FManualCurrentMax := CMax;
    FManualVoltageMin := VMin; FManualVoltageMax := VMax;
  end;
end;

procedure TMainWindow.AxisEditClick(Sender: TObject);
begin
  if EditManualAxis then FChart.Invalidate;
end;

procedure TMainWindow.ChartMouseWheel(Sender: TObject; Shift: TShiftState;
  WheelDelta: Integer; MousePos: TPoint; var Handled: Boolean);
var P: TPoint; Factor, Center, Half: Double; Step: Integer;
begin
  P := FChart.ScreenToClient(MousePos);
  if (P.X < 0) or (P.Y < 0) or
     (P.X >= FChart.Width) or (P.Y >= FChart.Height) then Exit;
  Step := -1;
  if WheelDelta < 0 then Step := 1;
  if GetKeyState(Ord('X')) < 0 then
  begin
    FWindowSlider.Position := Max(FWindowSlider.Min,
      Min(FWindowSlider.Max, FWindowSlider.Position + Step * 2));
    WindowSliderChange(nil);
    Handled := True;
    Exit;
  end;
  if GetKeyState(Ord('Z')) >= 0 then Exit;
  if FAxisMode.ItemIndex <> 3 then
  begin
    if not FHasChartScale then Exit;
    FManualCurrentMin := FLastCurrentMin;
    FManualCurrentMax := FLastCurrentMax;
    FManualVoltageMin := FLastVoltageMin;
    FManualVoltageMax := FLastVoltageMax;
    FManualFromWheel := True;
    try FAxisMode.ItemIndex := 3;
    finally FManualFromWheel := False; end;
    FPreviousAxisMode := 3;
    FAxisEdit.Enabled := True;
  end;
  Factor := 0.8;
  if WheelDelta < 0 then Factor := 1.25;
  Center := (FManualCurrentMin + FManualCurrentMax) / 2;
  Half := (FManualCurrentMax - FManualCurrentMin) * Factor / 2;
  FManualCurrentMin := Center - Half;
  FManualCurrentMax := Center + Half;
  Center := (FManualVoltageMin + FManualVoltageMax) / 2;
  Half := (FManualVoltageMax - FManualVoltageMin) * Factor / 2;
  FManualVoltageMin := Center - Half;
  FManualVoltageMax := Center + Half;
  FChart.Invalidate;
  Handled := True;
end;

procedure TMainWindow.WindowSliderChange(Sender: TObject);
begin
  FWindowCaption.Caption := Format('Window: %d s', [WindowSeconds]);
  FLastChartWindow := WindowSeconds;
  FChart.Invalidate;
end;

procedure TMainWindow.RefreshSliderChange(Sender: TObject);
begin
  FTimer.Interval := 1000 div FRefreshSlider.Position;
  FRefreshCaption.Caption := Format('Refresh: %d Hz (~%d ms)',
    [FRefreshSlider.Position, FTimer.Interval]);
end;

procedure TMainWindow.RefreshClick(Sender: TObject);
var Paths: TStringList; I: Integer; ID, Old: string;
begin
  Old := FDevice.Text;
  FDevice.Items.Clear;
  try
    Paths := TCCDevice.Paths;
    try
      for I := 0 to Paths.Count - 1 do
      begin
        ID := TCCDevice.DeviceID(Paths[I]);
        if FDevice.Items.IndexOf(ID) < 0 then FDevice.Items.Add(ID);
      end;
    finally Paths.Free; end;
    FDevice.ItemIndex := FDevice.Items.IndexOf(Old);
    if (FDevice.ItemIndex < 0) and (FDevice.Items.Count > 0) then
      FDevice.ItemIndex := 0;
    if FDevice.Items.Count = 0 then FStatus.Caption := 'No CC device found';
  except
    on E: Exception do FStatus.Caption := 'Enumeration error: ' + E.Message;
  end;
end;

procedure TMainWindow.ConnectClick(Sender: TObject);
begin
  if (FWorker <> nil) or (FDevice.ItemIndex < 0) then Exit;
  FStore.Reset(FDevice.Text);
  FDevice.Enabled := False;
  FRefresh.Enabled := False;
  FWorker := TSamplerThread.Create(FStore, FDevice.Text);
end;

procedure TMainWindow.DisconnectClick(Sender: TObject);
begin
  if FWorker <> nil then FWorker.Terminate;
end;

procedure TMainWindow.QueueControl(Command: Integer; VoltageMv, CurrentMa: Word);
begin
  FStore.Lock.Enter;
  try
    if not FStore.Running or FStore.ControlBusy or
       (FStore.PendingCommand <> 0) then Exit;
    FStore.PendingCommand := Command;
    FStore.PendingVoltage := VoltageMv;
    FStore.PendingCurrent := CurrentMa;
    if Command <> 1 then FStore.ControlBusy := True;
  finally FStore.Lock.Leave; end;
end;

procedure TMainWindow.PdOnClick(Sender: TObject);
begin
  if MessageDlg('Disconnect all devices from the CC output before enabling PD. '
    + 'The output voltage may change. Continue?', mtWarning, [mbYes, mbNo], 0) <> mrYes then Exit;
  QueueControl(3, 0, 0);
end;

procedure TMainWindow.PdOffClick(Sender: TObject);
begin
  if MessageDlg('Disabling PD interrupts the output. Confirm that the CC output '
    + 'is unloaded. Continue?', mtWarning, [mbYes, mbNo], 0) <> mrYes then Exit;
  QueueControl(4, 0, 0);
end;

procedure TMainWindow.PpsQueryClick(Sender: TObject);
begin
  QueueControl(1, 0, 0);
end;

procedure TMainWindow.PpsApplyClick(Sender: TObject);
var V, C: Integer; P: TCCPpsInfo; Valid: Boolean;
begin
  V := StrToIntDef(FPpsVoltage.Text, -1);
  C := StrToIntDef(FPpsCurrent.Text, -1);
  FStore.Lock.Enter;
  try P := FStore.Pps; Valid := FStore.PpsValid and P.OnState and P.Supported;
  finally FStore.Lock.Leave; end;
  if not Valid or (V < P.MinVoltageMv) or (V > P.MaxVoltageMv) or
     (C < P.MinCurrentMa) or (C > P.MaxCurrentMa) then
  begin
    MessageDlg('Enter integer mV and mA within the device-reported PPS range.',
      mtWarning, [mbOK], 0);
    Exit;
  end;
  if MessageDlg(Format('Request %.3f V / %.3f A? Confirm the CC is in PPS mode '
    + 'and any downstream device can tolerate the target voltage.',
    [V / 1000.0, C / 1000.0]), mtWarning, [mbYes, mbNo], 0) <> mrYes then Exit;
  QueueControl(2, Word(V), Word(C));
end;

function TMainWindow.ShowValue(Value: Double; Kind: Integer): string;
var UnitName: string; Display: Double;
begin
  Display := Value;
  case Kind of
    0: begin
      if not FVoltageSmall and (Abs(Value) < 0.98) then FVoltageSmall := True;
      if FVoltageSmall and (Abs(Value) >= 1.2) then FVoltageSmall := False;
      UnitName := 'V';
      if FVoltageSmall then begin Display := Value * 1000; UnitName := 'mV'; end;
    end;
    1: begin
      if not FCurrentLarge and (Abs(Value) >= 1.2) then FCurrentLarge := True;
      if FCurrentLarge and (Abs(Value) < 0.98) then FCurrentLarge := False;
      UnitName := 'A';
      if not FCurrentLarge then begin Display := Value * 1000; UnitName := 'mA'; end;
    end;
  else
    begin
      if not FPowerSmall and (Abs(Value) < 0.98) then FPowerSmall := True;
      if FPowerSmall and (Abs(Value) >= 1.2) then FPowerSmall := False;
      UnitName := 'W';
      if FPowerSmall then begin Display := Value * 1000; UnitName := 'mW'; end;
    end;
  end;
  if Abs(Display) >= 100 then Result := FormatFloat('0.00', Display)
  else Result := FormatFloat('0.0000', Display);
  Result := Result + ' ' + UnitName;
end;

procedure TMainWindow.Tick(Sender: TObject);
var Status: string; V, C, P: Double; Packets, Missing,
    Duplicate, Reverse: Cardinal; Running: Boolean;
    Duration, I, Index, N: Integer; Latest, VSum, CSum, PSum: Double;
    Pps: TCCPpsInfo; PpsValid, Busy, Ready: Boolean;
    PdStatus, PpsStatus: string;
begin
  if (FWorker <> nil) and
    (WaitForSingleObject(FWorker.Handle, 0) = WAIT_OBJECT_0) then
    FreeAndNil(FWorker);
  FStore.Lock.Enter;
  try
    Status := FStore.Status;
    V := FStore.Voltage; C := FStore.Current; P := FStore.Power;
    Packets := FStore.Packets; Missing := FStore.Missing;
    Duplicate := FStore.Duplicate; Reverse := FStore.Reverse;
    Running := FStore.Running;
    Pps := FStore.Pps; PpsValid := FStore.PpsValid;
    Busy := FStore.ControlBusy;
    PdStatus := FStore.PdStatus; PpsStatus := FStore.PpsStatus;
    Duration := DisplaySeconds;
    if (Packets > 0) and (Duration > 0) and (FStore.MeanCount > 0) then
    begin
      Index := (FStore.MeanHead + 999) mod 1000;
      Latest := FStore.Means[Index].Time;
      VSum := 0; CSum := 0; PSum := 0; N := 0;
      for I := 0 to FStore.MeanCount - 1 do
      begin
        Index := (FStore.MeanHead - 1 - I + 1000) mod 1000;
        if Latest - FStore.Means[Index].Time > Duration then Break;
        VSum := VSum + FStore.Means[Index].Voltage;
        CSum := CSum + FStore.Means[Index].Current;
        PSum := PSum + FStore.Means[Index].Power;
        Inc(N);
      end;
      if N > 0 then
      begin
        V := VSum / N; C := CSum / N; P := PSum / N;
      end;
    end;
  finally FStore.Lock.Leave; end;
  FStatus.Caption := Status;
  FCounts.Caption := Format('Packets %d / Missing %d / Duplicate %d / Reverse %d',
    [Packets, Missing, Duplicate, Reverse]);
  if Packets > 0 then
  begin
    FVoltage.Caption := ShowValue(V, 0);
    FCurrent.Caption := ShowValue(C, 1);
    FPower.Caption := ShowValue(P, 2);
  end else begin
    FVoltage.Caption := '-- V'; FCurrent.Caption := '-- mA'; FPower.Caption := '-- W';
  end;
  FConnect.Enabled := (FWorker = nil) and (FDevice.ItemIndex >= 0);
  FDisconnect.Enabled := Running;
  FDevice.Enabled := FWorker = nil;
  FRefresh.Enabled := FWorker = nil;
  FPdLabel.Caption := PdStatus;
  FPpsLabel.Caption := PpsStatus;
  if PpsValid and Pps.Supported then
    FPpsRange.Caption := Format('%d-%d mV / %d-%d mA',
      [Pps.MinVoltageMv, Pps.MaxVoltageMv, Pps.MinCurrentMa, Pps.MaxCurrentMa])
  else FPpsRange.Caption := 'PPS range unavailable';
  Ready := Running and (Packets > 0) and PpsValid and not Busy;
  FPdOn.Enabled := Ready and not Pps.OnState;
  FPdOff.Enabled := Ready and Pps.OnState;
  FPpsQuery.Enabled := Running and not Busy;
  Ready := Ready and Pps.OnState and Pps.Supported and
    (Pps.MinVoltageMv > 0) and (Pps.MinVoltageMv <= Pps.MaxVoltageMv) and
    (Pps.MinCurrentMa > 0) and (Pps.MinCurrentMa <= Pps.MaxCurrentMa);
  FPpsVoltage.Enabled := Ready;
  FPpsCurrent.Enabled := Ready;
  FPpsApply.Enabled := Ready;
  if (Packets <> FLastChartPackets) or
     (WindowSeconds <> FLastChartWindow) then
  begin
    FLastChartPackets := Packets;
    FLastChartWindow := WindowSeconds;
    FChart.Invalidate;
  end;
end;

procedure TMainWindow.PaintChart(Sender: TObject);
type TColumn = record
  Count: Integer;
  Voltage, Current, VoltageMin, VoltageMax, CurrentMin, CurrentMax: Double;
  PositiveVoltageMin, PositiveCurrentMin: Double;
end;
var Bitmap: TBitmap; Canvas: TCanvas; Data: array of TBucket;
    Columns: array of TColumn;
    I, Index, First, Count, W, H, LeftEdge, RightEdge, TopEdge,
    BottomEdge, X, LastX, Y, LastY, J: Integer;
    VMin, VMax, CMin, CMax, Span, StartTime, EndTime, Scale,
    VScale, PeakVMin, PeakVMax, PeakCMin, PeakCMax,
    AxisValue: Double;
    ChartHasData, LogMode: Boolean;
  function XPos(T: Double): Integer;
  begin Result := LeftEdge + Round((T - StartTime) / WindowSeconds *
    (RightEdge - LeftEdge)); end;
  function VPos(V: Double): Integer;
  var Ratio: Double;
  begin
    if LogMode then V := Ln(V) / Ln(10);
    Ratio := Max(0, Min(1, (V - VMin) / (VMax - VMin)));
    Result := BottomEdge - Round(Ratio *
      (BottomEdge - TopEdge));
  end;
  function CPos(C: Double): Integer;
  var Ratio: Double;
  begin
    if LogMode then C := Ln(C) / Ln(10);
    Ratio := Max(0, Min(1, (C - CMin) / (CMax - CMin)));
    Result := BottomEdge - Round(Ratio *
      (BottomEdge - TopEdge));
  end;
begin
  FStore.Lock.Enter;
  try
    Count := FStore.Count;
    SetLength(Data, Count);
    First := (FStore.Head - Count + 6200) mod 6200;
    for I := 0 to Count - 1 do
      Data[I] := FStore.Items[(First + I) mod 6200];
    PeakVMin := FStore.PeakVoltageMin; PeakVMax := FStore.PeakVoltageMax;
    PeakCMin := FStore.PeakCurrentMin; PeakCMax := FStore.PeakCurrentMax;
  finally FStore.Lock.Leave; end;
  W := FChart.Width; H := FChart.Height;
  if (W < 180) or (H < 120) then Exit;
  Bitmap := FBuffer;
    if (Bitmap.Width <> W) or (Bitmap.Height <> H) then
    begin Bitmap.Width := W; Bitmap.Height := H; end;
    Canvas := Bitmap.Canvas;
    Canvas.Brush.Color := clWhite; Canvas.FillRect(Rect(0, 0, W, H));
    LeftEdge := 65; RightEdge := W - 62; TopEdge := 22; BottomEdge := H - 34;
    Canvas.Brush.Color := $00FCFAF7;
    Canvas.FillRect(Rect(LeftEdge, TopEdge, RightEdge, BottomEdge));
    EndTime := 0;
    if Count > 0 then EndTime := Data[Count - 1].Time;
    StartTime := EndTime - WindowSeconds;
    ChartHasData := False;
    LogMode := FAxisMode.ItemIndex = 2;
    VMin := 1.0E30; CMin := 1.0E30;
    VMax := -1.0E30; CMax := -1.0E30;
    for I := 0 to Count - 1 do
      if Data[I].Time >= StartTime then
      begin
        ChartHasData := True;
        if LogMode then
        begin
          VMin := Min(VMin, Data[I].PositiveVoltageMin);
          VMax := Max(VMax, Data[I].VoltageMax);
          CMin := Min(CMin, Data[I].PositiveCurrentMin);
          CMax := Max(CMax, Data[I].CurrentMax);
        end else begin
          VMin := Min(VMin, Data[I].VoltageMin);
          VMax := Max(VMax, Data[I].VoltageMax);
          CMin := Min(CMin, Data[I].CurrentMin);
          CMax := Max(CMax, Data[I].CurrentMax);
        end;
      end;
    if FAxisMode.ItemIndex = 1 then
    begin
      VMin := PeakVMin; VMax := PeakVMax;
      CMin := PeakCMin; CMax := PeakCMax;
    end else if FAxisMode.ItemIndex = 3 then
    begin
      VMin := FManualVoltageMin; VMax := FManualVoltageMax;
      CMin := FManualCurrentMin; CMax := FManualCurrentMax;
    end;
    if LogMode then
    begin
      if (VMin >= 1.0E29) or (VMax <= 0) then
      begin VMin := 0.001; VMax := 10; end;
      if (CMin >= 1.0E29) or (CMax <= 0) then
      begin CMin := 0.000001; CMax := 1; end;
      if VMax <= VMin * 1.2 then
      begin VMin := VMin / 1.5; VMax := VMax * 1.5; end;
      if CMax <= CMin * 1.2 then
      begin CMin := CMin / 1.5; CMax := CMax * 1.5; end;
      VMin := Ln(VMin / 1.1) / Ln(10);
      VMax := Ln(VMax * 1.1) / Ln(10);
      CMin := Ln(CMin / 1.1) / Ln(10);
      CMax := Ln(CMax * 1.1) / Ln(10);
    end else if FAxisMode.ItemIndex <> 3 then
    begin
      if VMin >= 1.0E29 then
      begin VMin := 0; VMax := 5.5; end;
      if CMin >= 1.0E29 then
      begin CMin := 0; CMax := 1; end;
      Span := VMax - VMin;
      if Span < 0.01 then Span := Max(0.1, Abs(VMin) * 0.1);
      VMin := VMin - Span * 0.08; VMax := VMax + Span * 0.08;
      Span := CMax - CMin;
      if Span < 0.001 then Span := Max(0.01, Abs(CMin) * 0.1);
      CMin := CMin - Span * 0.08; CMax := CMax + Span * 0.08;
    end;
    if LogMode then
    begin
      FLastVoltageMin := Power(10, VMin);
      FLastVoltageMax := Power(10, VMax);
      FLastCurrentMin := Power(10, CMin);
      FLastCurrentMax := Power(10, CMax);
      FHasChartScale := True;
    end else
    begin
      FLastVoltageMin := VMin; FLastVoltageMax := VMax;
      FLastCurrentMin := CMin; FLastCurrentMax := CMax;
      FHasChartScale := True;
    end;
    Canvas.Font.Name := 'Segoe UI'; Canvas.Font.Size := 9;
    Canvas.Font.Color := clGray; Canvas.Pen.Color := $00E8E1DA;
    Scale := 1000;
    if FCurrentLarge then Scale := 1;
    VScale := 1;
    if FVoltageSmall then VScale := 1000;
    for J := 0 to 5 do
    begin
      Y := TopEdge + Round((BottomEdge - TopEdge) * J / 5);
      Canvas.MoveTo(LeftEdge, Y); Canvas.LineTo(RightEdge, Y);
      AxisValue := CMax - (CMax - CMin) * J / 5;
      if LogMode then AxisValue := Power(10, AxisValue);
      Canvas.Font.Color := CurrentPlotColor;
      Canvas.TextOut(2, Y - 7, FormatFloat('0.##', AxisValue * Scale));
      AxisValue := VMax - (VMax - VMin) * J / 5;
      if LogMode then AxisValue := Power(10, AxisValue);
      Canvas.Font.Color := VoltagePlotColor;
      Canvas.TextOut(RightEdge + 5, Y - 7,
        FormatFloat('0.##', AxisValue * VScale));
      X := LeftEdge + Round((RightEdge - LeftEdge) * J / 5);
      Canvas.MoveTo(X, TopEdge); Canvas.LineTo(X, BottomEdge);
      Canvas.Font.Color := clGray;
      Canvas.TextOut(X - 10, BottomEdge + 8, FormatFloat('0.0',
        StartTime + WindowSeconds * J / 5) + 's');
    end;
    Canvas.Font.Color := CurrentPlotColor;
    if FCurrentLarge then Canvas.TextOut(LeftEdge, 2, 'Current (A)')
    else Canvas.TextOut(LeftEdge, 2, 'Current (mA)');
    Canvas.Font.Color := VoltagePlotColor;
    if FVoltageSmall then Canvas.TextOut(RightEdge - 66, 2, 'Voltage (mV)')
    else Canvas.TextOut(RightEdge - 52, 2, 'Voltage (V)');
    if ChartHasData then
    begin
      // Aggregate all buckets in each pixel column, retaining peak ranges.
      SetLength(Columns, RightEdge - LeftEdge + 1);
      for I := 0 to Count - 1 do
        if Data[I].Time >= StartTime then
        begin
          X := XPos(Data[I].Time);
          if (X < LeftEdge) or (X > RightEdge) then Continue;
          Index := X - LeftEdge;
          if Columns[Index].Count = 0 then
          begin
            Columns[Index].VoltageMin := Data[I].VoltageMin;
            Columns[Index].VoltageMax := Data[I].VoltageMax;
            Columns[Index].CurrentMin := Data[I].CurrentMin;
            Columns[Index].CurrentMax := Data[I].CurrentMax;
            Columns[Index].PositiveVoltageMin := Data[I].PositiveVoltageMin;
            Columns[Index].PositiveCurrentMin := Data[I].PositiveCurrentMin;
          end else begin
            Columns[Index].VoltageMin := Min(Columns[Index].VoltageMin, Data[I].VoltageMin);
            Columns[Index].VoltageMax := Max(Columns[Index].VoltageMax, Data[I].VoltageMax);
            Columns[Index].CurrentMin := Min(Columns[Index].CurrentMin, Data[I].CurrentMin);
            Columns[Index].CurrentMax := Max(Columns[Index].CurrentMax, Data[I].CurrentMax);
            Columns[Index].PositiveVoltageMin := Min(
              Columns[Index].PositiveVoltageMin, Data[I].PositiveVoltageMin);
            Columns[Index].PositiveCurrentMin := Min(
              Columns[Index].PositiveCurrentMin, Data[I].PositiveCurrentMin);
          end;
          Inc(Columns[Index].Count);
          Columns[Index].Voltage := Columns[Index].Voltage + Data[I].Voltage;
          Columns[Index].Current := Columns[Index].Current + Data[I].Current;
        end;
      Canvas.Pen.Color := CurrentRangeColor;
      for Index := 0 to High(Columns) do
        if Columns[Index].Count > 0 then
        begin
          X := LeftEdge + Index;
          if not LogMode then
          begin
            Canvas.MoveTo(X, CPos(Columns[Index].CurrentMin));
            Canvas.LineTo(X, CPos(Columns[Index].CurrentMax));
          end else if (Columns[Index].PositiveCurrentMin < 1.0E29) and
                      (Columns[Index].CurrentMax > 0) then
          begin
            Canvas.MoveTo(X, CPos(Columns[Index].PositiveCurrentMin));
            Canvas.LineTo(X, CPos(Columns[Index].CurrentMax));
          end;
        end;
      Canvas.Pen.Color := CurrentPlotColor; LastX := -1; LastY := 0;
      for Index := 0 to High(Columns) do
        if Columns[Index].Count > 0 then
        begin
          if LogMode and (Columns[Index].Current <= 0) then
          begin LastX := -1; Continue; end;
          X := LeftEdge + Index;
          Y := CPos(Columns[Index].Current / Columns[Index].Count);
          if LastX >= 0 then begin Canvas.MoveTo(LastX, LastY); Canvas.LineTo(X, Y); end;
          LastX := X; LastY := Y;
        end;
      Canvas.Pen.Color := VoltagePlotColor; LastX := -1; LastY := 0;
      for Index := 0 to High(Columns) do
        if Columns[Index].Count > 0 then
        begin
          if LogMode and (Columns[Index].Voltage <= 0) then
          begin LastX := -1; Continue; end;
          X := LeftEdge + Index;
          Y := VPos(Columns[Index].Voltage / Columns[Index].Count);
          if LastX >= 0 then begin Canvas.MoveTo(LastX, LastY); Canvas.LineTo(X, Y); end;
          LastX := X; LastY := Y;
        end;
    end;
    FChart.Canvas.Draw(0, 0, Bitmap);
end;

end.
