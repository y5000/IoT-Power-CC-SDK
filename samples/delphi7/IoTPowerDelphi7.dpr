program IoTPowerDelphi7;

uses Forms, MainForm in 'MainForm.pas', CCWinUSB in 'CCWinUSB.pas';

begin
  Application.Initialize;
  Application.Title := 'IoT Power CC Delphi 7';
  Application.CreateForm(TMainWindow, MainWindow);
  Application.Run;
end.
