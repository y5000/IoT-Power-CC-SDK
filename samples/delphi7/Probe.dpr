program Probe;

{$APPTYPE CONSOLE}

uses Windows, SysUtils, Classes, CCWinUSB;

var Device: TCCDevice; Paths: TStringList; Frame: TCCSampleFrame;
    I, Packets: Integer; Started: DWORD; V, C, P: Double;
begin
  Paths := TCCDevice.Paths;
  try
    if Paths.Count = 0 then
    begin Writeln('No CC device found'); Halt(2); end;
    Writeln('Device: ', TCCDevice.DeviceID(Paths[0]));
    Device := TCCDevice.Create;
    try
      Device.Open(TCCDevice.DeviceID(Paths[0]));
      Started := GetTickCount;
      Packets := 0;
      while (GetTickCount - Started < 10000) and (Packets < 20) do
        if Device.ReadNext(Frame) then
        begin
          V := 0; C := 0; P := 0;
          for I := 0 to CCPointCount - 1 do
          begin
            V := V + Frame.Voltage[I];
            C := C + Frame.Current[I];
            P := P + Frame.Voltage[I] * Frame.Current[I];
          end;
          Inc(Packets);
          if Packets <= 3 then
            Writeln('ID=', Frame.PacketID, ' V=', FormatFloat('0.0000', V / 800),
              ' A=', FormatFloat('0.0000', C / 800),
              ' W=', FormatFloat('0.0000', P / 800));
        end;
      Writeln('Packets=', Packets);
      if Packets = 0 then Halt(3);
    finally
      Device.Free;
    end;
  finally
    Paths.Free;
  end;
end.
