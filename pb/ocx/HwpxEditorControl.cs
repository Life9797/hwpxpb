// PowerBuilder 12.1 에서 OLE 컨트롤로 쓰는 HWPX 에디터 (WebView2 기반 ActiveX).
//
// - 화면: 설치 폴더의 web\ (pb/dist) 를 https://hwpxpb.local/ 로 연다. 네트워크가 필요 없다.
// - PB → 에디터: 아래 공개 메서드. 모두 동기식이며 결과는 JSON 문자열 또는 bool.
// - 에디터 → PB: Ready / Loaded / ErrorOccurred 이벤트.
//
// 빌드: x86 (PB 12.1 은 32비트), .NET Framework 4.8, NuGet Microsoft.Web.WebView2
// 등록: regasm /codebase /tlb HwpxEditorOcx.dll  (관리자 권한, 32비트 regasm)
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;
using Microsoft.Win32;

namespace Hwpxpb
{
    [ComVisible(true)]
    [Guid("6B2E7C1A-3F4D-4E8B-9A51-2C7D0E9F1A01")]
    [InterfaceType(ComInterfaceType.InterfaceIsDual)]
    public interface IHwpxEditor
    {
        // mode: "form"(작성, 기본) / "edit"(편집, AllowEdit 필요) / "view"(보기, 읽기 전용). "작성"/"편집"/"보기" 도 됨
        [DispId(1)] bool Open(string path, string mode);
        [DispId(2)] bool OpenBase64(string base64, string fileName, string mode);
        [DispId(3)] bool SetMode(string mode);
        [DispId(4)] string GetSchema();
        [DispId(5)] string SetFields(string valuesJson, string comboSep);
        [DispId(6)] string GetFields(string comboSep);
        [DispId(7)] bool SaveAs(string path, string comboSep);
        [DispId(8)] string GetDocumentBase64(string comboSep);
        [DispId(9)] bool SavePdf(string path);
        [DispId(10)] string LastError { get; }
        [DispId(11)] bool IsReady { get; }
        [DispId(12)] int TimeoutSeconds { get; set; }
        [DispId(13)] string WebFolder { get; set; }
        [DispId(14)] bool PdfLandscape { get; set; }
        // 문서 전체 편집 권한. false(기본)면 작성(form)·보기(view)만 되고 Open/SetMode 의 "edit" 는 실패한다
        [DispId(15)] bool AllowEdit { get; set; }
        [DispId(32)] bool ShowMenu { get; set; }
        // 누름틀 묶음(이름 컬럼__x) 값을 잇고 나누는 구분자. 기본 "|", "" 이면 기본값
        [DispId(41)] string GroupSep { get; set; }
        // PB 12.1 에는 JSON 파서가 없으므로 JSON 없이 쓰는 메서드
        [DispId(20)] string GetFieldValue(string column, string comboSep);
        [DispId(21)] bool SetFieldValue(string column, string value, string comboSep);
        [DispId(22)] string GetFieldsTsv(string comboSep);
        [DispId(23)] string GetTable();
        [DispId(33)] string GetColumns(string order);
        // 에디터에 열지 않고 파일의 테이블명만 읽는다
        [DispId(35)] string GetTableFromFile(string path);
        // true = 편집(edit, AllowEdit 필요), false = 작성(form)
        [DispId(36)] bool SetEditMode(bool edit);
        // 지금 모드: form | edit | view
        [DispId(37)] string GetMode();
        // 문서 닫기 (빈 화면). 다시 Open 하기 전까지 값 읽기·저장·인쇄는 실패
        // askSave 를 빼면 false: 묻지 않고 저장 없이 닫는다. true 면 고친 문서일 때 저장할지 묻는다 (CloseResult)
        [DispId(38)] bool CloseDocument([Optional, DefaultParameterValue(false)] bool askSave);
        // 좌우 여백을 뺀 본문 폭을 화면 폭에 맞춘다 (세로는 스크롤)
        [DispId(42)] bool FitWidth();
        // true 면 문서를 열거나 모드·창 크기가 바뀔 때마다 FitWidth
        [DispId(43)] bool AutoFit { get; set; }
        // 사용자가 문서를 고쳤는지 (값 대입은 고침으로 치지 않음)
        [DispId(44)] bool IsModified();
        // 마지막 CloseDocument 결과: "save"(예) / "nosave"(아니오·묻지 않음·고치지 않음) / "cancel"(취소)
        [DispId(45)] string CloseResult { get; }
        // CloseResult 가 "save" 일 때 닫은 문서(HWPX)의 base64
        [DispId(46)] string ClosedDocumentBase64 { get; }
        // CloseResult 가 "save" 일 때 닫은 문서를 파일로 저장
        [DispId(47)] bool SaveClosedDocument(string path);
        // 에디터 단축키(Ctrl·Alt 조합, F1~F24) 잠금. 모든 모드에 적용
        // allow = 잠금 중에도 허용할 키 (예: "Ctrl+C,Ctrl+V"). 빼면 "" (허용 키 없음)
        [DispId(48)] bool SetShortcutLockModes(bool on, [Optional, DefaultParameterValue("")] string allow);
        [DispId(49)] bool GetShortcutLockModes();
        // 복구용 자동 저장 (기본 true). PC 에 저장되어 다음 실행에도 쓰인다
        [DispId(50)] bool RecoveryEnabled { get; set; }
        // 창 가림 감지 (기본 true). PC 에 저장, 다음 실행부터 적용. 디버거로 멈출 때 화면이 비면 false
        [DispId(51)] bool SetOcclusionDetection(bool on);
        [DispId(52)] bool GetOcclusionDetection();
        // Windows 프린터 선택 창. 고른 프린터 이름 (취소하면 "")
        [DispId(39)] string SelectPrinter();
        // 프린터 선택 창에서 프린터·매수를 고른 뒤 바로 인쇄. 취소하면 false
        [DispId(40)] bool PrintDialog();
        // 출력 (빈 칸 안내문은 찍지 않는다)
        [DispId(24)] bool Print();
        [DispId(25)] bool PrintTo(string printerName, int copies);
        [DispId(26)] string GetPrinters();
        [DispId(27)] string GetDefaultPrinter();
        // 양식 입력 이동 키 (예: "Ctrl+Tab", "F8"). "" 이면 그대로, "none" 이면 끔
        [DispId(28)] bool SetKeys(string nextObject, string prevObject, string nextField, string prevField);
        [DispId(29)] bool MoveObject(int delta);
    }

    [ComVisible(true)]
    [Guid("6B2E7C1A-3F4D-4E8B-9A51-2C7D0E9F1A02")]
    [InterfaceType(ComInterfaceType.InterfaceIsIDispatch)]
    public interface IHwpxEditorEvents
    {
        [DispId(1)] void Ready();
        [DispId(2)] void Loaded(string fileName, string table);
        [DispId(3)] void ErrorOccurred(string message);
        // CloseDocument 로 문서를 닫은 뒤. result = "save" / "nosave" (취소하면 오지 않음)
        [DispId(4)] void Closed(string result);
    }

    public delegate void ReadyHandler();
    public delegate void LoadedHandler(string fileName, string table);
    public delegate void ErrorHandler(string message);
    public delegate void ClosedHandler(string result);

    [ComVisible(true)]
    [Guid("6B2E7C1A-3F4D-4E8B-9A51-2C7D0E9F1A03")]
    [ProgId("Hwpxpb.Editor")]
    [ClassInterface(ClassInterfaceType.None)]
    [ComDefaultInterface(typeof(IHwpxEditor))]
    [ComSourceInterfaces(typeof(IHwpxEditorEvents))]
    public class HwpxEditorControl : UserControl, IHwpxEditor
    {
        public event ReadyHandler Ready;
        public event LoadedHandler Loaded;
        public event ErrorHandler ErrorOccurred;
        public event ClosedHandler Closed;

        private const string Host = "hwpxpb.local";
        private readonly WebView2 _web = new WebView2 { Dock = DockStyle.Fill };
        private readonly JavaScriptSerializer _json = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
        private readonly Dictionary<int, TaskCompletionSource<string>> _pending = new Dictionary<int, TaskCompletionSource<string>>();
        private int _nextCallId;
        private bool _ready;
        private string _lastError = "";

        public int TimeoutSeconds { get; set; } = 60;
        public string WebFolder { get; set; }
        public bool PdfLandscape { get; set; }
        public string LastError => _lastError;
        public bool IsReady => _ready;

        private bool _allowEdit;
        public bool AllowEdit
        {
            get => _allowEdit;
            set
            {
                _allowEdit = value;
                if (_ready) Call("setPermission", value ? "true" : "false");
            }
        }

        private string _groupSep = "|";
        /// <summary>누름틀 묶음(컬럼__x) 값을 잇고 나누는 구분자. 기본 "|"</summary>
        public string GroupSep
        {
            get => _groupSep;
            set
            {
                _groupSep = string.IsNullOrEmpty(value) ? "|" : value;
                if (_ready) Call("setGroupSep", _groupSep);
            }
        }

        private bool _showMenu;
        /// <summary>편집 권한자에게 작성 모드에서도 원래 메뉴·도구 모음을 보여 줄지</summary>
        public bool ShowMenu
        {
            get => _showMenu;
            set
            {
                _showMenu = value;
                if (_ready) Call("setShowMenu", value ? "true" : "false");
            }
        }

        private bool _autoFit;
        /// <summary>문서를 열거나 모드·창 크기가 바뀔 때마다 본문 폭 맞춤</summary>
        public bool AutoFit
        {
            get => _autoFit;
            set
            {
                _autoFit = value;
                if (_ready) Call("setAutoFit", value ? "true" : "false");
            }
        }

        private bool _shortcutLock;
        private string _shortcutAllow = ""; // 잠금 중에도 허용할 키

        private bool _recovery = true;
        private bool _recoverySet; // PB 가 정했는지 (안 정했으면 PC 에 저장된 값을 그대로 쓴다)
        /// <summary>복구용 자동 저장. 기본 true. 바꾼 값은 PC 에 저장되어 다음 실행에도 쓰인다</summary>
        public bool RecoveryEnabled
        {
            get
            {
                if (!_recoverySet && _ready)
                {
                    var r = Parse(Call("getRecovery"));
                    if (r != null && r.TryGetValue("recovery", out var v) && v is bool b) return b;
                }
                return _recovery;
            }
            set
            {
                _recovery = value;
                _recoverySet = true;
                if (_ready) Call("setRecovery", value ? "true" : "false");
            }
        }

        private string _closeResult = "";
        private string _closedDoc = "";
        public string CloseResult => _closeResult;
        public string ClosedDocumentBase64 => _closedDoc;
        private bool _waitForever; // 저장 확인 창처럼 사용자가 답할 때까지 기다리는 호출
        private int _callDepth;    // 진행 중인 Call 수 (기다리는 동안 PB 가 다시 부르면 2 이상)
        private const string Busy = "저장 확인 창이 열려 있습니다 (사용자 응답을 기다리는 중)";

        public HwpxEditorControl()
        {
            Controls.Add(_web);
            HandleCreated += async (s, e) => await InitAsync();
        }

        private async Task InitAsync()
        {
            try
            {
                var dataDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "hwpxpb", "WebView2");
                var baseDir = Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location);
                // 설치 폴더에 webview2\ (고정 버전 런타임)가 있으면 그것을 쓴다. 없으면 PC 에 설치된 런타임
                var fixedRuntime = Path.Combine(baseDir, "webview2");
                var browserDir = File.Exists(Path.Combine(fixedRuntime, "msedgewebview2.exe")) ? fixedRuntime : null;
                var options = new CoreWebView2EnvironmentOptions(BrowserArgs());
                var env = await CoreWebView2Environment.CreateAsync(browserDir, dataDir, options);
                await _web.EnsureCoreWebView2Async(env);
                var folder = WebFolder;
                if (string.IsNullOrEmpty(folder))
                    folder = Path.Combine(baseDir, "web");
                _web.CoreWebView2.SetVirtualHostNameToFolderMapping(Host, folder, CoreWebView2HostResourceAccessKind.Allow);
                _web.CoreWebView2.Settings.AreDefaultContextMenusEnabled = false;
                _web.CoreWebView2.Settings.AreDevToolsEnabled = false;
                _web.CoreWebView2.WebMessageReceived += OnWebMessage;
                // RecoveryEnabled 를 화면을 열기 전에 정했으면 주소로 넘긴다. 에디터는 시작하자마자 복구를 묻기 때문
                var url = "https://" + Host + "/index.html";
                if (_recoverySet) url += _recovery ? "?recovery=1" : "?recovery=0";
                _web.CoreWebView2.Navigate(url);
            }
            catch (Exception ex)
            {
                Fail("WebView2 초기화 실패: " + ex.Message);
            }
        }

        private void OnWebMessage(object sender, CoreWebView2WebMessageReceivedEventArgs e)
        {
            Dictionary<string, object> msg;
            try { msg = _json.Deserialize<Dictionary<string, object>>(e.TryGetWebMessageAsString()); }
            catch { return; }

            if (msg.TryGetValue("callId", out var idObj))
            {
                var id = Convert.ToInt32(idObj);
                if (_pending.TryGetValue(id, out var tcs))
                {
                    _pending.Remove(id);
                    tcs.TrySetResult(msg.TryGetValue("result", out var r) ? r as string : null);
                }
                return;
            }
            switch (msg.TryGetValue("event", out var ev) ? ev as string : null)
            {
                case "ready":
                    // PB 의 Ready 이벤트는 메뉴·권한 설정이 모두 끝난 뒤에만 알린다.
                    // ExecuteScriptAsync 는 반환된 Promise 의 완료를 기다리지 않으므로 JS 에서 완료 이벤트를 보낸다.
                    var setupScript = "window.hwpBridge.setGroupSep(" + _json.Serialize(_groupSep) +
                        ").then(function(){return window.hwpBridge.setShowMenu(" + (_showMenu ? "true" : "false") +
                        ");}).then(function(){return window.hwpBridge.setPermission(" + (_allowEdit ? "true" : "false") +
                        ");}).then(function(){return window.hwpBridge.setAutoFit(" + (_autoFit ? "true" : "false") +
                        ");}).then(function(){return window.hwpBridge.setShortcutLockModes(" + (_shortcutLock ? "true" : "false") + "," + _json.Serialize(_shortcutAllow) +
                        ");})" + (_recoverySet ? ".then(function(){return window.hwpBridge.setRecovery(" + (_recovery ? "true" : "false") + ");})" : "") +
                        ".then(function(){window.chrome.webview.postMessage(JSON.stringify({event:'permissionsReady'}));})" +
                        ".catch(function(e){window.chrome.webview.postMessage(JSON.stringify({event:'permissionError',message:String(e&&e.message||e)}));});";
                    _web.CoreWebView2.ExecuteScriptAsync(setupScript);
                    break;
                case "permissionsReady":
                    if (!_ready)
                    {
                        _ready = true;
                        Ready?.Invoke();
                    }
                    break;
                case "permissionError":
                    Fail("권한 초기화 실패: " + Str(msg, "message"));
                    break;
                case "loaded":
                    Loaded?.Invoke(Str(msg, "fileName"), Str(msg, "table"));
                    break;
            }
        }

        private static string Str(Dictionary<string, object> d, string k) => d.TryGetValue(k, out var v) ? v as string ?? "" : "";

        // ---- PB 에서 부르는 메서드 ------------------------------------------------

        public bool Open(string path, string mode)
        {
            try { return OpenBase64(Convert.ToBase64String(File.ReadAllBytes(path)), Path.GetFileName(path), mode); }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        public bool OpenBase64(string base64, string fileName, string mode)
        {
            // 이전에 닫은 문서(ClosedDocumentBase64)는 새 문서를 열면 버린다 (큰 문서를 계속 들고 있지 않게)
            _closedDoc = "";
            _closeResult = "";
            return Ok(Call("open", base64, fileName ?? "document.hwpx", Mode(mode)));
        }

        public bool SetMode(string mode) => Ok(Call("setMode", Mode(mode)));

        public string GetSchema() => Call("getSchema");

        public string SetFields(string valuesJson, string comboSep) => Call("setFields", valuesJson ?? "{}", Sep(comboSep));

        public string GetFields(string comboSep) => Call("getFields", Sep(comboSep));

        public string GetFieldValue(string column, string comboSep)
        {
            var values = Values(GetFields(comboSep));
            return values != null && values.TryGetValue(column ?? "", out var v) ? Convert.ToString(v) : "";
        }

        public bool SetFieldValue(string column, string value, string comboSep)
        {
            var r = Parse(SetFields(_json.Serialize(new Dictionary<string, string> { [column ?? ""] = value ?? "" }), comboSep));
            return r != null && r.TryGetValue("applied", out var a) && a is System.Collections.ArrayList list && list.Count > 0;
        }

        /// <summary>"컬럼\t값" 줄 목록. DataWindow ImportString 으로 바로 넣을 수 있다. 값의 줄바꿈·탭은 \n, \t 두 글자로 바꾼다.</summary>
        public string GetFieldsTsv(string comboSep)
        {
            var values = Values(GetFields(comboSep));
            if (values == null) return "";
            var sb = new System.Text.StringBuilder();
            foreach (var kv in values)
            {
                var v = Convert.ToString(kv.Value).Replace("\r\n", "\n").Replace("\n", "\\n").Replace("\t", "\\t");
                sb.Append(kv.Key).Append('\t').Append(v).Append("\r\n");
            }
            return sb.ToString();
        }

        /// <summary>DB 컬럼 이름을 탭으로 이어서. order = "document" | "created"(개체를 넣은 순서)</summary>
        public string GetColumns(string order)
        {
            var r = Parse(Call("getColumns", string.IsNullOrEmpty(order) ? "document" : order));
            if (r == null || !r.TryGetValue("columns", out var c) || !(c is System.Collections.IEnumerable list)) return "";
            var names = new List<string>();
            foreach (var x in list) names.Add(Convert.ToString(x));
            return string.Join("\t", names);
        }

        public string GetTable()
        {
            var r = Parse(GetSchema());
            return r != null && r.TryGetValue("table", out var t) ? t as string ?? "" : "";
        }

        /// <summary>에디터에 열지 않고 파일의 테이블명(dbtable=)만 읽는다. 열려 있는 문서는 그대로.</summary>
        public string GetTableFromFile(string path)
        {
            string b64;
            try { b64 = Convert.ToBase64String(File.ReadAllBytes(path)); }
            catch (Exception ex) { Fail(ex.Message); return ""; }
            var r = Parse(Call("tableOf", b64));
            return r != null && r.TryGetValue("table", out var t) ? t as string ?? "" : "";
        }

        public bool SetEditMode(bool edit) => SetMode(edit ? "edit" : "form");

        /// <summary>
        /// 문서 닫기. askSave = false 면 묻지 않고 저장 없이 닫는다.
        /// true 면 사용자가 고쳤을 때 에디터 화면에 "저장할까요?" (예/아니오/취소) 를 띄운다. 결과는 CloseResult,
        /// "save" 면 ClosedDocumentBase64 / SaveClosedDocument 로 저장한다. 취소하면 false (문서는 그대로).
        /// 사용자가 답할 때까지 TimeoutSeconds 없이 기다린다.
        /// </summary>
        public bool CloseDocument(bool askSave = false)
        {
            // 저장 확인 창이 이미 떠 있다 (그 창을 기다리는 동안 PB 단추로 다시 부름). 바깥 호출의 상태는 건드리지 않는다
            if (_waitForever) return Fail(Busy);
            _closeResult = "";
            _closedDoc = "";
            _lastError = "";
            _waitForever = askSave;
            Dictionary<string, object> r;
            try { r = Parse(Call("close", askSave ? "true" : "false")); }
            finally { _waitForever = false; }
            if (r == null || !(r.TryGetValue("ok", out var ok) && ok is bool okb && okb)) return false;
            var closed = r.TryGetValue("closed", out var c) && c is bool cb && cb;
            var save = r.TryGetValue("save", out var sv) && sv is bool sb && sb;
            _closeResult = !closed ? "cancel" : save ? "save" : "nosave";
            if (save) _closedDoc = Str(r, "document");
            if (closed)
            {
                // PB 의 이벤트는 이 호출이 끝난 뒤에 (재진입 방지)
                var result = _closeResult;
                BeginInvoke(new Action(() => Closed?.Invoke(result)));
            }
            return closed;
        }

        /// <summary>CloseResult 가 "save" 일 때 닫은 문서를 파일로 저장한다</summary>
        public bool SaveClosedDocument(string path)
        {
            if (string.IsNullOrEmpty(_closedDoc)) return Fail("저장할 문서가 없습니다 (CloseResult 가 save 가 아닙니다)");
            try
            {
                File.WriteAllBytes(path, Convert.FromBase64String(_closedDoc));
                return true;
            }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        /// <summary>사용자가 문서를 고쳤는지 (값 대입 SetFields 는 고침으로 치지 않는다)</summary>
        public bool IsModified()
        {
            var r = Parse(Call("isModified"));
            return r != null && r.TryGetValue("modified", out var m) && m is bool b && b;
        }

        /// <summary>좌우 여백을 뺀 본문 폭을 화면 폭에 맞춘다 (세로는 스크롤)</summary>
        public bool FitWidth() => Ok(Call("fitWidth"));

        /// <summary>
        /// 에디터 단축키(Ctrl·Alt 조합, F1~F24) 잠금. 글자 입력·방향키·Tab·Enter 와 양식 이동 키는 그대로.
        /// allow: 잠금 중에도 허용할 키를 쉼표로 (예: "Ctrl+C,Ctrl+V,Ctrl+Z"). "" 이면 허용 키 없음
        /// </summary>
        public bool SetShortcutLockModes(bool on, string allow = "")
        {
            var keys = allow ?? "";
            if (!Ok(Call("setShortcutLockModes", on ? "true" : "false", keys))) return false;
            _shortcutLock = on;
            _shortcutAllow = keys;
            return true;
        }

        public bool GetShortcutLockModes() => _shortcutLock;

        private const string SettingsKey = @"Software\hwpxpb";
        private const string OcclusionValue = "OcclusionDetection";

        /// <summary>
        /// 창 가림 감지 켜기/끄기 (기본 켜짐). PC 에 저장되고, 브라우저 인자라서 다음 실행부터 적용된다.
        /// 디버거로 멈추거나 한 줄씩 진행할 때 화면이 비면 끈다.
        /// </summary>
        public bool SetOcclusionDetection(bool on)
        {
            try
            {
                using (var k = Registry.CurrentUser.CreateSubKey(SettingsKey)) k.SetValue(OcclusionValue, on ? 1 : 0, RegistryValueKind.DWord);
                return true;
            }
            catch (Exception e)
            {
                return Fail("설정을 저장하지 못했습니다: " + e.Message);
            }
        }

        public bool GetOcclusionDetection() => OcclusionDetectionSetting();

        private static bool OcclusionDetectionSetting()
        {
            try
            {
                using (var k = Registry.CurrentUser.OpenSubKey(SettingsKey))
                    return !(k?.GetValue(OcclusionValue) is int v) || v != 0;
            }
            catch
            {
                return true;
            }
        }

        /// <summary>
        /// C++ 판과 같은 브라우저 인자. --disable-features 는 한 번만 (뒤의 것만 적용됨).
        /// CalculateNativeWinOcclusion: 창이 가려졌다고 판단하면 그리기를 멈추는 기능. 설정으로 끌 수 있다.
        /// </summary>
        private static string BrowserArgs()
        {
            var features = "msSmartScreenProtection" + (OcclusionDetectionSetting() ? "" : ",CalculateNativeWinOcclusion");
            return "--disable-features=" + features + " --disable-background-networking --disable-component-update --no-first-run";
        }

        public string SelectPrinter()
        {
            return ChoosePrinter(out var name, out _) ? name : "";
        }

        public bool PrintDialog()
        {
            return ChoosePrinter(out var name, out var copies) && PrintTo(name, copies);
        }

        private bool ChoosePrinter(out string name, out int copies)
        {
            name = "";
            copies = 1;
            _lastError = "";
            try
            {
                using (var dlg = new System.Windows.Forms.PrintDialog { AllowSomePages = false, AllowSelection = false, AllowPrintToFile = false, UseEXDialog = true })
                {
                    if (dlg.ShowDialog(this) != DialogResult.OK) return false;
                    name = dlg.PrinterSettings.PrinterName ?? "";
                    copies = dlg.PrinterSettings.Copies < 1 ? 1 : dlg.PrinterSettings.Copies;
                    return name.Length > 0;
                }
            }
            catch (Exception ex) { Fail(ex.Message); return false; }
        }

        public string GetMode()
        {
            var r = Parse(Call("getPermission"));
            return r != null && r.TryGetValue("mode", out var m) ? m as string ?? "" : "";
        }

        private Dictionary<string, object> Values(string fieldsJson)
        {
            var r = Parse(fieldsJson);
            return r != null && r.TryGetValue("values", out var v) ? v as Dictionary<string, object> : null;
        }

        public string GetDocumentBase64(string comboSep)
        {
            var r = Parse(Call("getDocument", Sep(comboSep)));
            return r != null && r.TryGetValue("hwpx", out var b) ? b as string : "";
        }

        public bool SaveAs(string path, string comboSep)
        {
            try
            {
                var b64 = GetDocumentBase64(comboSep);
                if (string.IsNullOrEmpty(b64)) return false;
                File.WriteAllBytes(path, Convert.FromBase64String(b64));
                return true;
            }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        /// <summary>
        /// 양식 입력에서 옮겨 다니는 키. 선택 개체(체크박스·라디오·드롭다운)와 누름틀 각각 다음/이전.
        /// 기본: Ctrl+Tab / Ctrl+Shift+Tab / Tab / Shift+Tab. "" 이면 바꾸지 않고 "none" 이면 끈다.
        /// </summary>
        public bool SetKeys(string nextObject, string prevObject, string nextField, string prevField)
        {
            var map = new Dictionary<string, object>();
            void Put(string name, string key)
            {
                if (string.IsNullOrEmpty(key)) return;
                map[name] = string.Equals(key, "none", StringComparison.OrdinalIgnoreCase) ? "" : key;
            }
            Put("nextObject", nextObject);
            Put("prevObject", prevObject);
            Put("nextField", nextField);
            Put("prevField", prevField);
            return Ok(Call("setKeys", _json.Serialize(map)));
        }

        /// <summary>다음(1)/이전(-1) 선택 개체로 옮긴다. 옮겼으면 true</summary>
        public bool MoveObject(int delta)
        {
            return Ok(Call("moveObject", delta < 0 ? "-1" : "1"));
        }

        /// <summary>인쇄 대화상자(미리보기)를 띄운다. 프린터·매수·쪽 범위는 사용자가 고른다.</summary>
        public bool Print()
        {
            if (!Ok(Call("preparePrint"))) return false;
            try
            {
                _web.CoreWebView2.ShowPrintUI(CoreWebView2PrintDialogKind.Browser);
                return true;
            }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        /// <summary>
        /// 대화상자 없이 바로 인쇄. printerName 이 "" 이거나, 이 PC 에 없는 프린터이거나, 쓸 수 없는 프린터면
        /// Windows 기본 프린터로 인쇄한다.
        /// </summary>
        public bool PrintTo(string printerName, int copies)
        {
            if (!Ok(Call("preparePrint"))) return false;
            try
            {
                var printer = printerName ?? "";
                if (printer != "" && !PrinterInstalled(printer)) printer = ""; // 없는 프린터 → 기본 프린터
                var status = PrintOnce(printer, copies);
                if (status == CoreWebView2PrintStatus.PrinterUnavailable && printer != "")
                    status = PrintOnce("", copies); // 설치는 됐지만 쓸 수 없는 프린터 → 기본 프린터로 한 번 더
                switch (status)
                {
                    case CoreWebView2PrintStatus.Succeeded: return true;
                    case CoreWebView2PrintStatus.PrinterUnavailable: return Fail("기본 프린터를 쓸 수 없습니다");
                    default: return Fail("인쇄 실패");
                }
            }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        private CoreWebView2PrintStatus PrintOnce(string printer, int copies)
        {
            var settings = NewPrintSettings();
            if (!string.IsNullOrEmpty(printer)) settings.PrinterName = printer;
            settings.Copies = copies < 1 ? 1 : copies;
            return Wait(_web.CoreWebView2.PrintAsync(settings));
        }

        private static bool PrinterInstalled(string name)
        {
            foreach (string n in System.Drawing.Printing.PrinterSettings.InstalledPrinters)
                if (string.Equals(n, name, StringComparison.OrdinalIgnoreCase)) return true;
            return false;
        }

        /// <summary>설치된 프린터 이름 (줄바꿈으로 구분)</summary>
        public string GetPrinters()
        {
            var names = new List<string>();
            foreach (string n in System.Drawing.Printing.PrinterSettings.InstalledPrinters) names.Add(n);
            return string.Join("\n", names);
        }

        public string GetDefaultPrinter()
        {
            return new System.Drawing.Printing.PrinterSettings().PrinterName;
        }

        private CoreWebView2PrintSettings NewPrintSettings()
        {
            var settings = _web.CoreWebView2.Environment.CreatePrintSettings();
            settings.Orientation = PdfLandscape ? CoreWebView2PrintOrientation.Landscape : CoreWebView2PrintOrientation.Portrait;
            settings.MarginTop = settings.MarginBottom = settings.MarginLeft = settings.MarginRight = 0;
            settings.ShouldPrintBackgrounds = true;
            settings.ShouldPrintHeaderAndFooter = false;
            return settings;
        }

        public bool SavePdf(string path)
        {
            if (!Ok(Call("preparePrint"))) return false;
            try
            {
                var settings = NewPrintSettings();
                var ok = Wait(_web.CoreWebView2.PrintToPdfAsync(path, settings));
                return ok || Fail("PDF 저장 실패: " + path);
            }
            catch (Exception ex) { return Fail(ex.Message); }
        }

        // ---- 내부 -------------------------------------------------------------

        /// <summary>window.hwpBridge.method(...args) 를 부르고 결과(JSON 문자열)를 기다린다.</summary>
        private string Call(string method, params string[] args)
        {
            if (!_ready)
            {
                Fail("에디터가 아직 준비되지 않았습니다 (Ready 이벤트 후 호출하세요)");
                return "{\"ok\":false,\"error\":\"not ready\"}";
            }
            // 저장 확인 창(CloseDocument(true))이 사용자 답을 기다리는 동안 PB 가 부른 다른 호출은 받지 않는다
            if (_waitForever && _callDepth > 0)
            {
                Fail(Busy);
                return _json.Serialize(new { ok = false, busy = true, error = Busy });
            }
            _callDepth++;
            try { return CallCore(method, args); }
            finally { _callDepth--; }
        }

        private string CallCore(string method, string[] args)
        {
            var id = ++_nextCallId;
            var tcs = new TaskCompletionSource<string>();
            _pending[id] = tcs;
            var argList = string.Join(",", Array.ConvertAll(args, a => _json.Serialize(a)));
            var script =
                "window.hwpBridge." + method + "(" + argList + ").then(function(r){" +
                "window.chrome.webview.postMessage(JSON.stringify({callId:" + id + ",result:r}));});";
            _web.CoreWebView2.ExecuteScriptAsync(script);
            try
            {
                var result = Wait(tcs.Task) ?? "{\"ok\":false,\"error\":\"no result\"}";
                var parsed = Parse(result);
                if (parsed != null && parsed.TryGetValue("ok", out var ok) && ok is bool b && !b)
                    Fail(Str(parsed, "error"));
                return result;
            }
            catch (Exception ex)
            {
                _pending.Remove(id);
                Fail(ex.Message);
                return _json.Serialize(new { ok = false, error = ex.Message });
            }
        }

        /// <summary>PB 의 UI 스레드를 막지 않도록 메시지를 돌리면서 기다린다.</summary>
        private T Wait<T>(Task<T> task)
        {
            var until = DateTime.UtcNow.AddSeconds(TimeoutSeconds);
            while (!task.IsCompleted)
            {
                if (_waitForever)
                {
                    if (IsDisposed || _web.CoreWebView2 == null) throw new InvalidOperationException("기다리는 동안 컨트롤이 닫혔습니다");
                }
                else if (DateTime.UtcNow > until) throw new TimeoutException("에디터 응답 시간 초과");
                Application.DoEvents();
                System.Threading.Thread.Sleep(5);
            }
            return task.GetAwaiter().GetResult();
        }

        private Dictionary<string, object> Parse(string json)
        {
            try { return _json.Deserialize<Dictionary<string, object>>(json); }
            catch { return null; }
        }

        private bool Ok(string json)
        {
            var r = Parse(json);
            return r != null && r.TryGetValue("ok", out var ok) && ok is bool b && b;
        }

        private bool Fail(string message)
        {
            _lastError = message ?? "";
            ErrorOccurred?.Invoke(_lastError);
            return false;
        }

        private static string Mode(string m) => string.IsNullOrEmpty(m) ? "form" : m.ToLowerInvariant();
        private static string Sep(string s) => string.IsNullOrEmpty(s) ? ":" : s;

        // ---- ActiveX 등록 (regasm 이 부른다) ------------------------------------

        [ComRegisterFunction]
        private static void Register(Type t)
        {
            using (var k = Registry.ClassesRoot.OpenSubKey(@"CLSID\" + t.GUID.ToString("B"), true))
            {
                k.CreateSubKey("Control").Close();
                using (var misc = k.CreateSubKey("MiscStatus")) misc.SetValue("", "131457");
                using (var tlb = k.CreateSubKey("TypeLib")) tlb.SetValue("", Marshal.GetTypeLibGuidForAssembly(t.Assembly).ToString("B"));
                var v = t.Assembly.GetName().Version;
                using (var ver = k.CreateSubKey("Version")) ver.SetValue("", v.Major + "." + v.Minor);
            }
        }

        [ComUnregisterFunction]
        private static void Unregister(Type t)
        {
            Registry.ClassesRoot.DeleteSubKeyTree(@"CLSID\" + t.GUID.ToString("B"), false);
        }
    }
}
