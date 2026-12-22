; HwpxEditor 설치 프로그램 (Inno Setup 6). .github/workflows/ocx.yml 이 판마다 한 번씩 컴파일한다.
;   ISCC /DKind=native|dotnet /DSrc=<zip 에 넣는 폴더> /DOutName=<exe 이름> /DEdition=<판 이름> /DAppVer=<버전> hwpxpb.iss
; 설치 폴더는 묻지 않는다. 순서: /DIR= 명령줄 > 이전 설치 폴더 > exe 옆 setup.ini 의 Dir= > C:\hwpxpb
; 파일을 풀고 OCX 를 등록한다 (C++ 판 regsvr32, .NET 판 regasm). 제거하면 등록을 풀고 지운다.

#ifndef Kind
  #define Kind "native"
#endif
#ifndef AppVer
  #define AppVer "0.0.0"
#endif
#ifndef Edition
  #define Edition "C++"
#endif

[Setup]
#if Kind == "dotnet"
AppId={{1481369E-0950-45BC-9152-D824F98C5ABC}
#else
AppId={{8C801335-6A25-493A-9356-ACF9C82B257F}
#endif
AppName=HwpxEditor ({#Edition})
AppVersion={#AppVer}
AppPublisher=hwpxpb
DefaultDirName={code:DefaultDir}
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
CreateAppDir=yes
PrivilegesRequired=admin
MinVersion=6.1sp1
OutputDir=..\..\out
OutputBaseFilename={#OutName}
Compression=lzma2
SolidCompression=yes
UninstallDisplayName=HwpxEditor ({#Edition})
SetupLogging=yes
CloseApplications=no

[Languages]
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"

[Messages]
HelpTextNote=%n[HwpxEditor 설치 폴더]%n  기본 폴더: C:\hwpxpb (설치 중에는 폴더를 묻지 않습니다)%n  폴더 지정: /DIR="D:\Apps\hwpxpb"%n  창 없이 설치: /VERYSILENT /SUPPRESSMSGBOXES /DIR="D:\Apps\hwpxpb"%n  설정 파일: 이 exe 옆에 setup.ini 를 두고%n      [Setup]%n      Dir=D:\Apps\hwpxpb%n  다시 설치하면 이전에 설치한 폴더를 그대로 씁니다 (/DIR 를 주면 그 폴더).%n  설치 기록 남기기: /LOG="C:\hwpxpb-setup.log"%n  C++ 판과 .NET 판은 한 PC 에 하나만 설치하세요.

[Files]
#if Kind == "dotnet"
Source: "{#Src}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion restartreplace uninsrestartdelete
#else
Source: "{#Src}\HwpxEditor.ocx"; DestDir: "{app}"; Flags: ignoreversion regserver 32bit restartreplace uninsrestartdelete
Source: "{#Src}\*"; Excludes: "HwpxEditor.ocx"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion
#endif

[Code]
function DefaultDir(Param: String): String;
var
  Ini: String;
begin
  Result := 'C:\hwpxpb';
  Ini := ExpandConstant('{src}\setup.ini');
  if FileExists(Ini) then
    Result := GetIniString('Setup', 'Dir', Result, Ini);
end;

#if Kind == "dotnet"
function InitializeSetup(): Boolean;
var
  Rel: Cardinal;
begin
  Result := True;
  if not RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full', 'Release', Rel) then
    Rel := 0;
  if Rel < 528040 then
  begin
    SuppressibleMsgBox('.NET Framework 4.8 이 설치되어 있지 않습니다.' + #13#10 +
      '.NET Framework 4.8 런타임을 설치하고 PC 를 다시 시작한 뒤 설치하세요.' + #13#10 +
      '또는 .NET 이 필요 없는 C++ 판(HwpxEditor-native-setup.exe)을 쓰세요.', mbCriticalError, MB_OK, IDOK);
    Result := False;
  end;
end;

function RegAsm(Args: String): Integer;
begin
  // PB 12.1 은 32비트라 32비트 regasm 을 쓴다
  if not Exec(ExpandConstant('{win}\Microsoft.NET\Framework\v4.0.30319\regasm.exe'), Args, '',
              SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
  Log(Format('regasm %s -> %d', [Args, Result]));
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    if (RegAsm('/codebase /tlb "' + ExpandConstant('{app}\HwpxEditorOcx.dll') + '"') <> 0)
       or not RegKeyExists(HKCR, 'Hwpxpb.Editor\CLSID') then
      SuppressibleMsgBox('OCX 등록에 실패했습니다. /LOG 로 설치 기록을 남겨 확인하세요.', mbError, MB_OK, IDOK);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    RegAsm('/u /tlb "' + ExpandConstant('{app}\HwpxEditorOcx.dll') + '"');
end;
#endif
