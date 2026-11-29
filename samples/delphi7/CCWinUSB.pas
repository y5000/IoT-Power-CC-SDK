unit CCWinUSB;

interface

uses Windows, SysUtils, Classes;

const
  CCPointCount = 800;

type
  TCCSampleFrame = record
    PacketID: Cardinal;
    Voltage: array[0..CCPointCount - 1] of Double;
    Current: array[0..CCPointCount - 1] of Double; // amperes
  end;

  TCCPpsInfo = record
    OnState, Supported: Boolean;
    VoltageMv, CurrentMa, MinVoltageMv, MaxVoltageMv,
      MinCurrentMa, MaxCurrentMa: Word;
  end;

  TCCDevice = class
  private
    FFile: THandle;
    FUSB: Pointer;
    FInPipe, FOutPipe: Byte;
    FPending: array of Byte;
    FCalibration: array[0..7] of Single;
    FCalibrated: Boolean;
    FPps: TCCPpsInfo;
    FPpsValid, FNewPps, FSetReply: Boolean;
    procedure Transfer(IsRead: Boolean; Buffer: Pointer; Capacity: Cardinal;
      var Transferred: Cardinal);
    procedure Append(const Buffer; Count: Cardinal);
    procedure Drop(Count: Integer);
  public
    constructor Create;
    destructor Destroy; override;
    class function Paths: TStringList;
    class function DeviceID(const Path: string): string;
    procedure Open(const ID: string);
    procedure Close;
    function ReadNext(var Frame: TCCSampleFrame): Boolean;
    procedure QueryStatus;
    procedure QueryPps;
    procedure SetPps(VoltageMv, CurrentMa: Word);
    procedure SetPdEnabled(Enabled: Boolean);
    function TakeSetReply: Boolean;
    function TakePpsReply: Boolean;
    property Pps: TCCPpsInfo read FPps;
    property PpsValid: Boolean read FPpsValid;
    property Calibrated: Boolean read FCalibrated;
  end;

implementation

const
  USBInterfaceGUID: TGUID = '{A5DCBF10-6530-11D2-901F-00C04FB951ED}';
  DIGCF_PRESENT = $02;
  DIGCF_DEVICEINTERFACE = $10;
  ERROR_NO_MORE_ITEMS = 259;
  ERROR_IO_PENDING = 997;
  ERROR_SEM_TIMEOUT = 121;
  ERROR_TIMEOUT = 1460;
  PIPE_TRANSFER_TIMEOUT = $03;
  USBD_PIPE_TYPE_BULK = 2;

type
  TInterfaceData = packed record
    cbSize: DWORD;
    InterfaceClassGuid: TGUID;
    Flags: DWORD;
    Reserved: DWORD;
  end;

  TPipeInfo = packed record
    PipeType: DWORD;
    PipeID: Byte;
    Padding1: Byte;
    MaximumPacketSize: Word;
    Interval: Byte;
    Padding2: array[0..2] of Byte;
  end;

function SetupDiGetClassDevsW(ClassGuid: Pointer; Enumerator: PWideChar;
  Parent: HWND; Flags: DWORD): THandle; stdcall; external 'setupapi.dll';
function SetupDiEnumDeviceInterfaces(DeviceInfoSet: THandle;
  DeviceInfoData: Pointer; InterfaceClassGuid: Pointer; Index: DWORD;
  var Data: TInterfaceData): LongBool; stdcall; external 'setupapi.dll';
function SetupDiGetDeviceInterfaceDetailW(DeviceInfoSet: THandle;
  var Data: TInterfaceData; Detail: Pointer; DetailSize: DWORD;
  RequiredSize: PDWORD; DeviceInfoData: Pointer): LongBool;
  stdcall; external 'setupapi.dll';
function SetupDiDestroyDeviceInfoList(DeviceInfoSet: THandle): LongBool;
  stdcall; external 'setupapi.dll';

function WinUsb_Initialize(FileHandle: THandle; var USBHandle: Pointer): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_Free(USBHandle: Pointer): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_QueryInterfaceSettings(USBHandle: Pointer; Alternate: Byte;
  Descriptor: Pointer): LongBool; stdcall; external 'winusb.dll';
function WinUsb_QueryPipe(USBHandle: Pointer; Alternate, Index: Byte;
  PipeInformation: Pointer): LongBool; stdcall; external 'winusb.dll';
function WinUsb_SetPipePolicy(USBHandle: Pointer; PipeID, PolicyType: Byte;
  ValueLength: Cardinal; Value: Pointer): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_ReadPipe(USBHandle: Pointer; PipeID: Byte; Buffer: Pointer;
  Length: Cardinal; var Transferred: Cardinal; Overlapped: Pointer): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_WritePipe(USBHandle: Pointer; PipeID: Byte; Buffer: Pointer;
  Length: Cardinal; var Transferred: Cardinal; Overlapped: Pointer): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_GetOverlappedResult(USBHandle: Pointer; Overlapped: Pointer;
  var Transferred: Cardinal; Wait: LongBool): LongBool;
  stdcall; external 'winusb.dll';
function WinUsb_AbortPipe(USBHandle: Pointer; PipeID: Byte): LongBool;
  stdcall; external 'winusb.dll';
function CancelIoEx(FileHandle: THandle; Overlapped: Pointer): LongBool;
  stdcall; external 'kernel32.dll';

function Read16(const P: PByte): Word;
begin
  Result := P^ or (Word(PByte(Cardinal(P) + 1)^) shl 8);
end;

function Read32(const P: PByte): Cardinal;
begin
  Result := Read16(P) or (Cardinal(Read16(PByte(Cardinal(P) + 2))) shl 16);
end;

function FiniteNumber(Value: Double): Boolean;
begin
  Result := (Value = Value) and (Abs(Value) < 1.0E20);
end;

constructor TCCDevice.Create;
begin
  inherited Create;
  FFile := INVALID_HANDLE_VALUE;
end;

destructor TCCDevice.Destroy;
begin
  Close;
  inherited Destroy;
end;

class function TCCDevice.DeviceID(const Path: string): string;
var Lower: string; First, Second, Third: Integer;
begin
  Result := '';
  Lower := LowerCase(Path);
  if (Pos('vid_1209', Lower) = 0) or (Pos('pid_7301', Lower) = 0) then Exit;
  First := Pos('#', Path);
  if First = 0 then Exit;
  Second := First + Pos('#', Copy(Path, First + 1, MaxInt));
  if Second <= First then Exit;
  Third := Second + Pos('#', Copy(Path, Second + 1, MaxInt));
  if Third <= Second then Exit;
  Result := UpperCase(Copy(Path, Second + 1, Third - Second - 1));
end;

class function TCCDevice.Paths: TStringList;
var SetHandle: THandle; Item: TInterfaceData; Index, Needed: DWORD;
    Bytes: array of Byte; Path: string;
begin
  Result := TStringList.Create;
  SetHandle := SetupDiGetClassDevsW(@USBInterfaceGUID, nil, 0,
    DIGCF_PRESENT or DIGCF_DEVICEINTERFACE);
  if SetHandle = INVALID_HANDLE_VALUE then
    raise Exception.CreateFmt('SetupDiGetClassDevs: %d', [GetLastError]);
  try
    Index := 0;
    while True do
    begin
      FillChar(Item, SizeOf(Item), 0);
      Item.cbSize := SizeOf(Item); // 28 bytes on Win32.
      if not SetupDiEnumDeviceInterfaces(SetHandle, nil, @USBInterfaceGUID,
        Index, Item) then
      begin
        if GetLastError <> ERROR_NO_MORE_ITEMS then
          raise Exception.CreateFmt('SetupDiEnumDeviceInterfaces: %d', [GetLastError]);
        Break;
      end;
      Needed := 0;
      SetupDiGetDeviceInterfaceDetailW(SetHandle, Item, nil, 0, @Needed, nil);
      if (Needed >= 8) and (Needed < 65536) then
      begin
        SetLength(Bytes, Needed);
        FillChar(Bytes[0], Needed, 0);
        PDWORD(@Bytes[0])^ := 6; // cbSize of Unicode detail struct on Win32.
        if SetupDiGetDeviceInterfaceDetailW(SetHandle, Item, @Bytes[0],
          Needed, nil, nil) then
        begin
          Path := PWideChar(@Bytes[4]);
          if DeviceID(Path) <> '' then Result.Add(Path);
        end;
      end;
      Inc(Index);
    end;
  finally
    SetupDiDestroyDeviceInfoList(SetHandle);
  end;
end;

procedure TCCDevice.Close;
begin
  if FUSB <> nil then begin WinUsb_Free(FUSB); FUSB := nil; end;
  if FFile <> INVALID_HANDLE_VALUE then begin CloseHandle(FFile); FFile := INVALID_HANDLE_VALUE; end;
  FInPipe := 0; FOutPipe := 0;
  FCalibrated := False;
  FillChar(FPps, SizeOf(FPps), 0);
  FPpsValid := False; FNewPps := False; FSetReply := False;
  SetLength(FPending, 0);
end;

procedure TCCDevice.Transfer(IsRead: Boolean; Buffer: Pointer;
  Capacity: Cardinal; var Transferred: Cardinal);
var Ov: TOverlapped; EventHandle: THandle; OK: LongBool;
    ErrorCode, WaitCode: DWORD; Pipe: Byte;
begin
  FillChar(Ov, SizeOf(Ov), 0);
  EventHandle := CreateEvent(nil, True, False, nil);
  if EventHandle = 0 then raise Exception.Create('CreateEvent failed');
  Ov.hEvent := EventHandle;
  Transferred := 0;
  try
    if IsRead then
    begin
      Pipe := FInPipe;
      OK := WinUsb_ReadPipe(FUSB, Pipe, Buffer, Capacity, Transferred, @Ov);
    end else begin
      Pipe := FOutPipe;
      OK := WinUsb_WritePipe(FUSB, Pipe, Buffer, Capacity, Transferred, @Ov);
    end;
    ErrorCode := GetLastError;
    if not OK and (ErrorCode = ERROR_IO_PENDING) then
    begin
      WaitCode := WaitForSingleObject(EventHandle, 1000);
      if WaitCode = WAIT_OBJECT_0 then
        OK := WinUsb_GetOverlappedResult(FUSB, @Ov, Transferred, False)
      else begin
        if IsRead then WinUsb_AbortPipe(FUSB, Pipe);
        CancelIoEx(FFile, @Ov);
        WinUsb_GetOverlappedResult(FUSB, @Ov, Transferred, True);
        if IsRead and (WaitCode = WAIT_TIMEOUT) then
        begin Transferred := 0; Exit; end;
        raise Exception.Create('USB transfer wait failed');
      end;
      ErrorCode := GetLastError;
    end;
    if not OK then
    begin
      if IsRead and ((ErrorCode = ERROR_SEM_TIMEOUT) or
        (ErrorCode = ERROR_TIMEOUT)) then
      begin Transferred := 0; Exit; end;
      raise Exception.CreateFmt('WinUSB transfer: %d', [ErrorCode]);
    end;
    if not IsRead and (Transferred <> Capacity) then
      raise Exception.Create('Short USB command write');
    if Transferred > Capacity then raise Exception.Create('USB transfer overflow');
  finally
    CloseHandle(EventHandle);
  end;
end;

procedure TCCDevice.Open(const ID: string);
var List: TStringList; I, Index: Integer; Path: WideString;
    Descriptor: array[0..8] of Byte; Pipe: TPipeInfo;
    Timeout: Cardinal;
begin
  Close;
  List := Paths;
  try
    Index := -1;
    for I := 0 to List.Count - 1 do
      if DeviceID(List[I]) = UpperCase(ID) then begin Index := I; Break; end;
    if Index < 0 then raise Exception.Create('USB device not found');
    Path := List[Index];
  finally
    List.Free;
  end;
  try
    FFile := CreateFileW(PWideChar(Path), GENERIC_READ or GENERIC_WRITE,
      FILE_SHARE_READ or FILE_SHARE_WRITE, nil, OPEN_EXISTING,
      FILE_FLAG_OVERLAPPED, 0);
    if FFile = INVALID_HANDLE_VALUE then
      raise Exception.CreateFmt('CreateFileW: %d', [GetLastError]);
    if not WinUsb_Initialize(FFile, FUSB) then
      raise Exception.CreateFmt('WinUsb_Initialize: %d', [GetLastError]);
    FillChar(Descriptor, SizeOf(Descriptor), 0);
    if not WinUsb_QueryInterfaceSettings(FUSB, 0, @Descriptor[0]) then
      raise Exception.Create('WinUsb_QueryInterfaceSettings failed');
    for I := 0 to Descriptor[4] - 1 do
    begin
      FillChar(Pipe, SizeOf(Pipe), 0);
      if not WinUsb_QueryPipe(FUSB, 0, I, @Pipe) then
        raise Exception.Create('WinUsb_QueryPipe failed');
      if Pipe.PipeType = USBD_PIPE_TYPE_BULK then
        if (Pipe.PipeID and $80) <> 0 then FInPipe := Pipe.PipeID
        else FOutPipe := Pipe.PipeID;
    end;
    if (FInPipe = 0) or (FOutPipe = 0) then
      raise Exception.Create('Bulk IN/OUT endpoint missing');
    Timeout := 500;
    if not WinUsb_SetPipePolicy(FUSB, FInPipe, PIPE_TRANSFER_TIMEOUT,
      SizeOf(Timeout), @Timeout) then
      raise Exception.Create('WinUsb_SetPipePolicy failed');
    QueryStatus;
  except
    Close;
    raise;
  end;
end;

procedure TCCDevice.QueryStatus;
var Query: array[0..63] of Byte; Written: Cardinal;
begin
  FillChar(Query, SizeOf(Query), 0);
  Query[0] := $55; Query[1] := $AA; Query[2] := $40; Query[3] := $04;
  Query[62] := $0A; Query[63] := $0D;
  Transfer(False, @Query[0], SizeOf(Query), Written);
end;

procedure TCCDevice.QueryPps;
var Query: array[0..63] of Byte; Written: Cardinal;
begin
  FillChar(Query, SizeOf(Query), 0);
  Query[0] := $55; Query[1] := $AA; Query[2] := $40; Query[3] := $08;
  Query[62] := $0A; Query[63] := $0D;
  Transfer(False, @Query[0], SizeOf(Query), Written);
end;

procedure TCCDevice.SetPps(VoltageMv, CurrentMa: Word);
var Query: array[0..63] of Byte; Written: Cardinal;
begin
  FillChar(Query, SizeOf(Query), 0);
  Query[0] := $55; Query[1] := $AA; Query[2] := $40; Query[3] := $06;
  Query[4] := 1;
  Query[5] := Byte(VoltageMv); Query[6] := Byte(VoltageMv shr 8);
  Query[7] := Byte(CurrentMa); Query[8] := Byte(CurrentMa shr 8);
  Query[62] := $0A; Query[63] := $0D;
  FSetReply := False;
  Transfer(False, @Query[0], SizeOf(Query), Written);
end;

procedure TCCDevice.SetPdEnabled(Enabled: Boolean);
var Query: array[0..63] of Byte; Written: Cardinal;
begin
  FillChar(Query, SizeOf(Query), 0);
  Query[0] := $55; Query[1] := $AA; Query[2] := $40; Query[3] := $06;
  if Enabled then Query[4] := 1;
  Query[5] := $E4; Query[6] := $0C; // 3300 mV
  Query[7] := $D0; Query[8] := $07; // 2000 mA
  Query[62] := $0A; Query[63] := $0D;
  FSetReply := False;
  Transfer(False, @Query[0], SizeOf(Query), Written);
end;

function TCCDevice.TakeSetReply: Boolean;
begin
  Result := FSetReply;
  FSetReply := False;
end;

function TCCDevice.TakePpsReply: Boolean;
begin
  Result := FNewPps;
  FNewPps := False;
end;

procedure TCCDevice.Append(const Buffer; Count: Cardinal);
var Old: Integer;
begin
  if Count = 0 then Exit;
  Old := Length(FPending);
  if Old + Integer(Count) > 65536 then
    raise Exception.Create('USB frame buffer exceeded limit');
  SetLength(FPending, Old + Integer(Count));
  Move(Buffer, FPending[Old], Count);
end;

procedure TCCDevice.Drop(Count: Integer);
var Remaining: Integer;
begin
  Remaining := Length(FPending) - Count;
  if Remaining > 0 then Move(FPending[Count], FPending[0], Remaining);
  SetLength(FPending, Remaining);
end;

function TCCDevice.ReadNext(var Frame: TCCSampleFrame): Boolean;
var Bytes: array[0..4095] of Byte; Got: Cardinal; Reads, I, Size,
    Marker, CurrentRange, Code: Integer; RawVoltage, RawCurrent: Word;
    Voltage, CurrentMA: Double; P: PByte;
begin
  Result := False;
  for Reads := 1 to 8 do
  begin
    while Length(FPending) >= 4 do
    begin
      Marker := 0;
      while (Marker + 1 < Length(FPending)) and
        not ((FPending[Marker] = $AA) and (FPending[Marker + 1] = $55)) do
        Inc(Marker);
      if Marker + 1 >= Length(FPending) then
      begin
        if FPending[Length(FPending) - 1] = $AA then
          Drop(Length(FPending) - 1)
        else SetLength(FPending, 0);
        Break;
      end;
      if Marker > 0 then Drop(Marker);
      if Length(FPending) < 4 then Break;
      Size := Read16(@FPending[2]);
      if (Size < 8) or (Size > 4096) then begin Drop(1); Continue; end;
      if Length(FPending) < Size then Break;
      if (FPending[Size - 2] <> $0A) or (FPending[Size - 1] <> $0D) then
      begin Drop(1); Continue; end;
      if (Size = 64) and (FPending[4] = $04) and (FPending[5] = $04) then
      begin
        Move(FPending[6], FCalibration[0], SizeOf(FCalibration));
        for I := 0 to 7 do
          if not FiniteNumber(FCalibration[I]) then
            raise Exception.Create('Invalid calibration value');
        for I := 0 to 3 do
          if FCalibration[I * 2] <= 0 then
            raise Exception.Create('Invalid calibration slope');
        FCalibrated := True;
        Drop(Size);
        Continue;
      end;
      if (Size = 64) and (FPending[4] = $08) and (FPending[5] = $04) then
      begin
        FPps.OnState := FPending[6] <> 0;
        FPps.Supported := FPending[7] <> 0;
        FPps.VoltageMv := Read16(@FPending[8]);
        FPps.CurrentMa := Read16(@FPending[10]);
        FPps.MinVoltageMv := Read16(@FPending[12]);
        FPps.MaxVoltageMv := Read16(@FPending[14]);
        FPps.MinCurrentMa := Read16(@FPending[16]);
        FPps.MaxCurrentMa := Read16(@FPending[18]);
        FPpsValid := True;
        FNewPps := True;
        Drop(Size);
        Continue;
      end;
      if (Size = 64) and (FPending[4] = $06) and (FPending[5] = $04) then
      begin
        FSetReply := True;
        Drop(Size);
        Continue;
      end;
      if (Size = 3212) and (FPending[4] = $01) and
        (FPending[5] = $04) and FCalibrated then
      begin
        for I := 0 to CCPointCount - 1 do
        begin
          P := @FPending[6 + I * 4];
          RawVoltage := Read16(P);
          RawCurrent := Read16(PByte(Cardinal(P) + 2));
          Voltage := RawVoltage * FCalibration[0] * 100 + FCalibration[1];
          CurrentRange := RawCurrent shr 14;
          CurrentMA := 0;
          if CurrentRange <> 0 then
          begin
            Code := RawCurrent and $0FFF;
            CurrentMA := (Code * FCalibration[CurrentRange * 2] * 100
              - Voltage + FCalibration[CurrentRange * 2 + 1]) / 1000;
          end;
          if not FiniteNumber(Voltage) or not FiniteNumber(CurrentMA) then
            raise Exception.Create('Non-finite sample value');
          Frame.Voltage[I] := Voltage;
          Frame.Current[I] := CurrentMA / 1000;
        end;
        Frame.PacketID := Read32(@FPending[3206]);
        Drop(Size);
        Result := True;
        Exit;
      end;
      Drop(Size);
    end;
    Transfer(True, @Bytes[0], SizeOf(Bytes), Got);
    if Got = 0 then Exit;
    Append(Bytes[0], Got);
  end;
end;

end.
