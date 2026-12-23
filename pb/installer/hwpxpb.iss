; HwpxEditor 설치 프로그램 (Inno Setup 6). 파일은 들어 있지 않고, /URL 에서 zip 을 받아 설치 폴더에 풀고 OCX 를 등록한다.
;   HwpxEditor-setup.exe /URL="ftp://서버/hwpx/" [/USER=아이디 /PASS=비밀번호] [/DIR="C:\hwpxpb"] [/EDITION=dotnet]
; 판: Windows 10 이상 HwpxEditor-native.zip, Windows 7·8 HwpxEditor-native-win7.zip (WebView2 109 포함).
;     .NET 판(HwpxEditorOcx.zip)은 명령줄 /EDITION=dotnet 으로만 설치한다.
; /URL 이 .zip 으로 끝나면 그 파일을, 아니면 그 폴더의 판별 zip 을 받는다 (ftp, http, https).
; 제거하면 등록을 풀고, 설치할 때 푼 파일·폴더만 지운다 (/DIR 로 준 폴더의 다른 파일은 남긴다).

#ifndef AppVer
  #define AppVer "0.0.0"
#endif

[Setup]
AppId={{8C801335-6A25-493A-9356-ACF9C82B257F}
AppName=HwpxEditor
AppVersion={#AppVer}
AppPublisher=hwpxpb
DefaultDirName=C:\hwpxpb
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableWelcomePage=yes
PrivilegesRequired=admin
MinVersion=6.1sp1
OutputDir=..\..\out
OutputBaseFilename=HwpxEditor-setup
Compression=lzma2
SolidCompression=yes
UninstallDisplayName=HwpxEditor
SetupLogging=yes
CloseApplications=no

[Languages]
#if FileExists(AddBackslash(CompilerPath) + "Languages\Korean.isl")
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"
#else
Name: "en"; MessagesFile: "compiler:Default.isl"
#endif

[Messages]
HelpTextNote=%n[HwpxEditor 설치]%n받을 곳(필수):%n  /URL="ftp://서버/hwpx/"   폴더면 판에 맞는 zip 을 받습니다%n  /URL="http://서버/hwpx/HwpxEditor-native.zip"   zip 을 직접 지정%n계정: /USER=아이디 /PASS=비밀번호   (없으면 익명 FTP. 주소에 ftp://아이디:비밀번호@서버/ 로 써도 됨)%n설치 폴더: /DIR="D:\Apps\hwpxpb"   (기본 C:\hwpxpb, 다시 설치하면 이전 폴더)%n판: Windows 10 이상 C++ 판, Windows 7·8 C++ Win7 판(WebView2 109 포함)이 자동으로 골라집니다.%n  /EDITION=dotnet   .NET Framework 4.8 판 (명령줄로만)%n  /EDITION=native 또는 win7   C++ 판을 직접 고름%n창 없이: /VERYSILENT /SUPPRESSMSGBOXES   (/PROGRESS 를 더하면 작은 진행 창만 보임)   기록: /LOG="C:\hwpxpb-setup.log"%nPB 등 HwpxEditor 를 쓰는 프로그램을 닫고 설치하세요.

[Code]
const
  INTERNET_OPEN_TYPE_PRECONFIG = 0;
  INTERNET_FLAG_RELOAD = $80000000;
  INTERNET_FLAG_NO_CACHE_WRITE = $04000000;
  INTERNET_FLAG_PASSIVE = $08000000;
  HTTP_QUERY_CONTENT_LENGTH = 5;
  HTTP_QUERY_STATUS_CODE = 19;
  HTTP_QUERY_FLAG_NUMBER = $20000000;
  STATE_FILE = 'hwpxpb-setup.txt';
  INTERNET_SERVICE_FTP = 1;
  GENERIC_READ = $80000000;
  FTP_TRANSFER_TYPE_BINARY = 2;

function InternetOpen(Agent: String; AccessType: DWORD; Proxy: String; ProxyBypass: String; Flags: DWORD): THandle;
  external 'InternetOpenW@wininet.dll stdcall';
function InternetOpenUrl(Session: THandle; Url: String; Headers: String; HeadersLength: DWORD; Flags: DWORD; Context: DWORD): THandle;
  external 'InternetOpenUrlW@wininet.dll stdcall';
function InternetConnect(Session: THandle; Server: String; Port: Integer; User: String; Pass: String; Service: DWORD; Flags: DWORD; Context: DWORD): THandle;
  external 'InternetConnectW@wininet.dll stdcall';
function FtpOpenFile(Connect: THandle; FileName: String; Access: DWORD; Flags: DWORD; Context: DWORD): THandle;
  external 'FtpOpenFileW@wininet.dll stdcall';
function InternetReadFile(Handle: THandle; Buffer: AnsiString; ToRead: DWORD; var Read: DWORD): BOOL;
  external 'InternetReadFile@wininet.dll stdcall';
function HttpQueryInfo(Request: THandle; InfoLevel: DWORD; var Buffer: DWORD; var BufferLength: DWORD; var Index: DWORD): BOOL;
  external 'HttpQueryInfoW@wininet.dll stdcall';
function FtpGetFileSize(Handle: THandle; var SizeHigh: DWORD): DWORD;
  external 'FtpGetFileSize@wininet.dll stdcall';
function InternetCloseHandle(Handle: THandle): BOOL;
  external 'InternetCloseHandle@wininet.dll stdcall';

var
  Page: TOutputProgressWizardPage;
  // /VERYSILENT /PROGRESS 일 때 띄우는 작은 진행 창
  Form: TSetupForm;
  FormText1, FormText2: TNewStaticText;
  FormBar: TNewProgressBar;

function Edition(): String;
var
  V: TWindowsVersion;
begin
  Result := Lowercase(ExpandConstant('{param:EDITION|}'));
  if Result = '' then
  begin
    GetWindowsVersionEx(V);
    if V.Major >= 10 then Result := 'native' else Result := 'win7';
  end;
end;

function ZipName(Ed: String): String;
begin
  if Ed = 'dotnet' then Result := 'HwpxEditorOcx.zip'
  else if Ed = 'win7' then Result := 'HwpxEditor-native-win7.zip'
  else Result := 'HwpxEditor-native.zip';
end;

function OcxFile(Ed: String): String;
begin
  if Ed = 'dotnet' then Result := 'HwpxEditorOcx.dll' else Result := 'HwpxEditor.ocx';
end;

function MB(N: Int64): String;
begin
  Result := IntToStr(N div 1048576) + '.' + IntToStr((N mod 1048576) * 10 div 1048576) + ' MB';
end;

function HasSwitch(Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Name) = 0 then Result := True;
end;

// 창 없는 설치(/SILENT, /VERYSILENT)에서도 /PROGRESS 면 버튼 없는 작은 진행 창을 띄운다
procedure ShowProgressForm();
begin
  Form := CreateCustomForm(ScaleX(460), ScaleY(96), False, False);
  Form.Caption := 'HwpxEditor 설치';
  Form.BorderIcons := [];
  Form.Position := poScreenCenter;
  FormText1 := TNewStaticText.Create(Form);
  FormText1.Parent := Form;
  FormText1.Left := ScaleX(12); FormText1.Top := ScaleY(12);
  FormText1.AutoSize := False; FormText1.Width := ScaleX(436); FormText1.Height := ScaleY(16);
  FormText2 := TNewStaticText.Create(Form);
  FormText2.Parent := Form;
  FormText2.Left := ScaleX(12); FormText2.Top := ScaleY(32);
  FormText2.AutoSize := False; FormText2.Width := ScaleX(436); FormText2.Height := ScaleY(16);
  FormBar := TNewProgressBar.Create(Form);
  FormBar.Parent := Form;
  FormBar.Left := ScaleX(12); FormBar.Top := ScaleY(56);
  FormBar.Width := ScaleX(436); FormBar.Height := ScaleY(20);
  FormBar.Style := npbstMarquee;
  Form.Show;
  Form.Repaint;
end;

procedure UiText(Msg1, Msg2: String);
begin
  if Page <> nil then Page.SetText(Msg1, Msg2);
  if Form <> nil then
  begin
    FormText1.Caption := Msg1;
    FormText2.Caption := Msg2;
    Form.Repaint;
  end;
end;

procedure UiMarquee(On: Boolean);
begin
  if Page <> nil then
    if On then Page.ProgressBar.Style := npbstMarquee else Page.ProgressBar.Style := npbstNormal;
  if Form <> nil then
  begin
    if On then FormBar.Style := npbstMarquee else FormBar.Style := npbstNormal;
    Form.Repaint;
  end;
end;

procedure UiProgress(Position, Max: Integer);
begin
  if Page <> nil then Page.SetProgress(Position, Max);
  if Form <> nil then
  begin
    FormBar.Max := Max;
    FormBar.Position := Position;
    Form.Repaint;
  end;
end;

procedure Status(Msg: String);
begin
  Log(Msg);
  UiText(Msg, '');
end;

// %XX 를 글자로 (주소 안의 아이디·비밀번호)
function UrlDecode(S: String): String;
var
  I: Integer;
begin
  Result := '';
  I := 1;
  while I <= Length(S) do
  begin
    if (S[I] = '%') and (I + 2 <= Length(S)) then
    begin
      Result := Result + Chr(StrToIntDef('$' + Copy(S, I + 1, 2), 63));
      I := I + 3;
    end else
    begin
      Result := Result + S[I];
      I := I + 1;
    end;
  end;
end;

// 주소를 나눈다. 주소 안의 아이디:비밀번호@ 는 떼어 User/Pass 로 (로그·메시지에는 뗀 주소만 쓴다)
procedure SplitUrl(Url: String; var Scheme, Host, Path, User, Pass, Clean: String; var Port: Integer);
var
  Rest, Auth: String;
  P: Integer;
begin
  Scheme := ''; Host := ''; Path := '/'; User := ''; Pass := ''; Port := 0;
  P := Pos('://', Url);
  if P > 0 then begin Scheme := Lowercase(Copy(Url, 1, P - 1)); Rest := Copy(Url, P + 3, Length(Url)); end
  else Rest := Url;
  P := Pos('/', Rest);
  if P > 0 then begin Path := Copy(Rest, P, Length(Rest)); Rest := Copy(Rest, 1, P - 1); end;
  // 마지막 @ 앞이 아이디[:비밀번호]
  P := Length(Rest);
  while (P > 0) and (Rest[P] <> '@') do P := P - 1;
  if P > 0 then
  begin
    Auth := Copy(Rest, 1, P - 1);
    Rest := Copy(Rest, P + 1, Length(Rest));
    P := Pos(':', Auth);
    if P > 0 then begin User := UrlDecode(Copy(Auth, 1, P - 1)); Pass := UrlDecode(Copy(Auth, P + 1, Length(Auth))); end
    else User := UrlDecode(Auth);
  end;
  Host := Rest;
  P := Pos(':', Rest);
  if P > 0 then begin Host := Copy(Rest, 1, P - 1); Port := StrToIntDef(Copy(Rest, P + 1, Length(Rest)), 0); end;
  Clean := Scheme + '://' + Rest + Path;
end;

// URL 의 파일을 Dest 로 받는다. 오류면 설명을 돌려준다
function Download(Url, Dest: String): String;
var
  Net, Conn, H: THandle;
  Buf: AnsiString;
  Got, Len, Idx, Code, Hi: DWORD;
  Total, Done: Int64;
  F: TFileStream;
  Scheme, Host, Path, User, Pass, Clean: String;
  Port: Integer;
begin
  Result := '';
  SplitUrl(Url, Scheme, Host, Path, User, Pass, Clean, Port);
  // /USER, /PASS 가 주소 안의 계정보다 앞선다
  if ExpandConstant('{param:USER|}') <> '' then User := ExpandConstant('{param:USER|}');
  if ExpandConstant('{param:PASS|}') <> '' then Pass := ExpandConstant('{param:PASS|}');
  Url := Clean;
  if User <> '' then Log('받을 곳 ' + Clean + ' (계정 지정됨)') else Log('받을 곳 ' + Clean);
  Conn := 0;
  Net := InternetOpen('HwpxEditor-setup', INTERNET_OPEN_TYPE_PRECONFIG, '', '', 0);
  if Net = 0 then begin Result := '인터넷 기능을 열 수 없습니다 (' + IntToStr(DLLGetLastError) + ')'; exit; end;
  try
    if Scheme = 'ftp' then
    begin
      // FTP 는 직접 로그인한다 (비밀번호에 @ : / 같은 글자가 있어도 된다). 계정이 없으면 익명
      if User = '' then begin User := 'anonymous'; Pass := 'hwpxpb@'; end;
      if Port = 0 then Port := 21;
      Conn := InternetConnect(Net, Host, Port, User, Pass, INTERNET_SERVICE_FTP, INTERNET_FLAG_PASSIVE, 0);
      if Conn = 0 then
      begin
        Code := DLLGetLastError;
        if Code = 12014 then Result := 'FTP 로그인 실패: 아이디/비밀번호(/USER, /PASS)를 확인하세요 (오류 12014): ' + Clean
        else Result := 'FTP 서버에 접속하지 못했습니다 (오류 ' + IntToStr(Code) + '): ' + Clean;
        exit;
      end;
      H := FtpOpenFile(Conn, Path, GENERIC_READ, FTP_TRANSFER_TYPE_BINARY or INTERNET_FLAG_RELOAD, 0);
      if H = 0 then begin Result := 'FTP 에서 파일을 열지 못했습니다 (오류 ' + IntToStr(DLLGetLastError) + '). 경로를 확인하세요: ' + Clean; exit; end;
    end else
    begin
      if User <> '' then
        Url := Scheme + '://' + User + ':' + Pass + '@' + Copy(Clean, Length(Scheme) + 4, Length(Clean));
      H := InternetOpenUrl(Net, Url, '', 0, INTERNET_FLAG_RELOAD or INTERNET_FLAG_NO_CACHE_WRITE or INTERNET_FLAG_PASSIVE, 0);
      Url := Clean;
      if H = 0 then begin Result := '접속하지 못했습니다 (오류 ' + IntToStr(DLLGetLastError) + '): ' + Clean; exit; end;
    end;
    try
      Total := -1;
      Len := 4; Idx := 0;
      if HttpQueryInfo(H, HTTP_QUERY_STATUS_CODE or HTTP_QUERY_FLAG_NUMBER, Code, Len, Idx) then
      begin
        if Code <> 200 then begin Result := '서버 응답 ' + IntToStr(Code) + ': ' + Url; exit; end;
        Len := 4; Idx := 0;
        if HttpQueryInfo(H, HTTP_QUERY_CONTENT_LENGTH or HTTP_QUERY_FLAG_NUMBER, Code, Len, Idx) then Total := Code;
      end else
      begin
        Hi := 0;
        Code := FtpGetFileSize(H, Hi);
        if Code <> $FFFFFFFF then Total := Code;
      end;
      UiMarquee(Total <= 0);
      F := TFileStream.Create(Dest, fmCreate);
      try
        Done := 0;
        SetLength(Buf, 65536);
        repeat
          if not InternetReadFile(H, Buf, 65536, Got) then
          begin
            Result := '받는 중 끊겼습니다 (오류 ' + IntToStr(DLLGetLastError) + ')';
            exit;
          end;
          if Got > 0 then
          begin
            F.WriteBuffer(Buf, Got);
            Done := Done + Got;
            if Total > 0 then
            begin
              UiText('받는 중: ' + Url, MB(Done) + ' / ' + MB(Total));
              UiProgress(Done div 1024, Total div 1024);
            end else
              UiText('받는 중: ' + Url, MB(Done));
          end;
        until Got = 0;
      finally
        F.Free;
      end;
      Log(Format('받음 %s (%s)', [Url, MB(Done)]));
      if (Total > 0) and (Done <> Total) then Result := '파일을 다 받지 못했습니다 (' + MB(Done) + ' / ' + MB(Total) + ')'
      else if Done = 0 then Result := '받은 파일이 비어 있습니다: ' + Url;
    finally
      InternetCloseHandle(H);
    end;
  finally
    if Conn <> 0 then InternetCloseHandle(Conn);
    InternetCloseHandle(Net);
  end;
end;

// 실제 파일 이름. Name 은 탐색기 설정에 따라 확장자를 숨긴 표시 이름이라 Path 끝을 쓴다
function ItemName(It: Variant): String;
begin
  Result := ExtractFileName(It.Path);
end;

// zip 안의 파일이 Dir 에 모두 있는지 (하위 폴더 포함)
function AllPresent(Folder: Variant; Dir: String): Boolean;
var
  I: Integer;
  It: Variant;
begin
  Result := True;
  for I := 0 to Folder.Items.Count - 1 do
  begin
    It := Folder.Items.Item(I);
    if It.IsFolder then
      Result := AllPresent(It.GetFolder, Dir + '\' + ItemName(It))
    else
      Result := FileExists(Dir + '\' + ItemName(It));
    if not Result then exit;
  end;
end;

// Windows 기본 zip 기능으로 푼다 (Windows 7 에도 있음). 같은 이름의 이전 파일·폴더는 먼저 지운다
function Unzip(Zip, Dir: String; var Names: TArrayOfString): String;
var
  Shell, Src, It: Variant;
  I, Waited: Integer;
  P: String;
begin
  Result := '';
  ForceDirectories(Dir);
  Shell := CreateOleObject('Shell.Application');
  Src := Shell.NameSpace(Zip);
  SetArrayLength(Names, Src.Items.Count);
  for I := 0 to Src.Items.Count - 1 do
  begin
    It := Src.Items.Item(I);
    Names[I] := ItemName(It);
    P := Dir + '\' + Names[I];
    if DirExists(P) then DelTree(P, True, True, True)
    else if FileExists(P) then DeleteFile(P);
    if DirExists(P) or FileExists(P) then
    begin
      Result := P + ' 을(를) 지울 수 없습니다. PB 등 HwpxEditor 를 쓰는 프로그램을 닫고 다시 설치하세요.';
      exit;
    end;
  end;
  // 4 진행 창 없음, 16 모두 예, 512 폴더 만들기 확인 없음, 1024 오류 창 없음
  Shell.NameSpace(Dir).CopyHere(Src.Items, 4 or 16 or 512 or 1024);
  Waited := 0;
  while not AllPresent(Src, Dir) do
  begin
    if Waited > 600000 then begin Result := '압축을 다 풀지 못했습니다: ' + Dir; exit; end;
    Sleep(250);
    Waited := Waited + 250;
    UiText('압축을 푸는 중: ' + Dir, IntToStr(Waited div 1000) + '초');
  end;
  Sleep(1000);
end;

function RunExe(Exe, Args: String): Integer;
begin
  if not Exec(Exe, Args, '', SW_HIDE, ewWaitUntilTerminated, Result) then Result := -1;
  Log(Format('%s %s -> %d', [Exe, Args, Result]));
end;

function RegisterOcx(Ed, Dir: String; Unreg: Boolean): Integer;
var
  F: String;
begin
  F := '"' + Dir + '\' + OcxFile(Ed) + '"';
  // PB 12.1 은 32비트라 32비트 regsvr32·regasm 을 쓴다
  if Ed = 'dotnet' then
  begin
    if Unreg then Result := RunExe(ExpandConstant('{win}\Microsoft.NET\Framework\v4.0.30319\RegAsm.exe'), '/u /tlb ' + F)
    else Result := RunExe(ExpandConstant('{win}\Microsoft.NET\Framework\v4.0.30319\RegAsm.exe'), '/codebase /tlb ' + F);
  end else
  begin
    if Unreg then Result := RunExe(ExpandConstant('{syswow64}\regsvr32.exe'), '/s /u ' + F)
    else Result := RunExe(ExpandConstant('{syswow64}\regsvr32.exe'), '/s ' + F);
  end;
end;

// 이전 설치 기록: 첫 줄 = 판, 나머지 = 푼 파일·폴더 이름
procedure UnregisterPrevious(Dir: String);
var
  L: TArrayOfString;
begin
  if LoadStringsFromFile(Dir + '\' + STATE_FILE, L) and (GetArrayLength(L) > 0) then
    if FileExists(Dir + '\' + OcxFile(L[0])) then RegisterOcx(L[0], Dir, True);
end;

function InitializeSetup(): Boolean;
var
  Rel: Cardinal;
  Ed: String;
begin
  Result := True;
  Ed := Edition();
  if (Ed <> 'native') and (Ed <> 'win7') and (Ed <> 'dotnet') then
  begin
    SuppressibleMsgBox('/EDITION 은 native, win7, dotnet 중 하나입니다: ' + Ed, mbCriticalError, MB_OK, IDOK);
    Result := False;
    exit;
  end;
  if ExpandConstant('{param:URL|}') = '' then
  begin
    SuppressibleMsgBox('받을 곳을 /URL 로 지정하세요.' + #13#10 +
      '예: HwpxEditor-setup.exe /URL="ftp://서버/hwpx/"' + #13#10 + '자세한 사용법: HwpxEditor-setup.exe /?',
      mbCriticalError, MB_OK, IDOK);
    Result := False;
    exit;
  end;
  if Ed = 'dotnet' then
  begin
    if not RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full', 'Release', Rel) then Rel := 0;
    if Rel < 528040 then
    begin
      SuppressibleMsgBox('.NET Framework 4.8 이 설치되어 있지 않습니다. 설치하고 PC 를 다시 시작한 뒤 설치하세요.' + #13#10 +
        '또는 /EDITION 없이 실행해 C++ 판을 설치하세요.', mbCriticalError, MB_OK, IDOK);
      Result := False;
    end;
  end;
end;

procedure InitializeWizard();
begin
  Page := CreateOutputProgressPage('HwpxEditor 설치', '받아서 풀고 등록합니다.');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Ed, Url, Dir, Zip: String;
  Names, State: TArrayOfString;
  I: Integer;
begin
  Ed := Edition();
  Url := ExpandConstant('{param:URL|}');
  if CompareText(Copy(Url, Length(Url) - 3, 4), '.zip') <> 0 then
  begin
    if Url[Length(Url)] <> '/' then Url := Url + '/';
    Url := Url + ZipName(Ed);
  end;
  Dir := ExpandConstant('{app}');
  Zip := ExpandConstant('{tmp}\') + ZipName(Ed);
  Log('판 ' + Ed + ', 폴더 ' + Dir);
  // 창 없는 설치에서는 마법사 쪽을 띄우지 않는다 (숨은 채로 메시지 처리만 맡는다). /PROGRESS 면 작은 진행 창만 띄운다
  if not WizardSilent then Page.Show
  else if HasSwitch('/PROGRESS') then ShowProgressForm();
  try
    Result := Download(Url, Zip);
    if Result <> '' then exit;
    Status('기존 등록을 푸는 중...');
    UnregisterPrevious(Dir);
    Status('압축을 푸는 중: ' + Dir);
    UiMarquee(True);
    Result := Unzip(Zip, Dir, Names);
    if Result <> '' then exit;
    if not FileExists(Dir + '\' + OcxFile(Ed)) then
    begin
      Result := 'zip 에 ' + OcxFile(Ed) + ' 이(가) 없습니다. 받을 곳과 판을 확인하세요: ' + ZipName(Ed);
      exit;
    end;
    SetArrayLength(State, GetArrayLength(Names) + 1);
    State[0] := Ed;
    for I := 0 to GetArrayLength(Names) - 1 do State[I + 1] := Names[I];
    SaveStringsToFile(Dir + '\' + STATE_FILE, State, False);
    Status('OCX 등록 중...');
    if (RegisterOcx(Ed, Dir, False) <> 0) or not RegKeyExists(HKCR, 'Hwpxpb.Editor\CLSID') then
      Result := OcxFile(Ed) + ' 등록에 실패했습니다. /LOG 로 설치 기록을 남겨 확인하세요.';
  finally
    if not WizardSilent then Page.Hide;
    if Form <> nil then begin Form.Close; Form.Free; Form := nil; end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Dir, P: String;
  L: TArrayOfString;
  I: Integer;
begin
  if CurUninstallStep <> usUninstall then exit;
  Dir := ExpandConstant('{app}');
  if not LoadStringsFromFile(Dir + '\' + STATE_FILE, L) then exit;
  if GetArrayLength(L) > 0 then RegisterOcx(L[0], Dir, True);
  for I := 1 to GetArrayLength(L) - 1 do
  begin
    if L[I] = '' then continue;
    P := Dir + '\' + L[I];
    if DirExists(P) then DelTree(P, True, True, True) else DeleteFile(P);
  end;
  DeleteFile(Dir + '\' + STATE_FILE);
end;
