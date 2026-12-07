// PowerBuilder 12.1 에서 OLE 컨트롤로 쓰는 HWPX 에디터 (C++/ATL + WebView2). .NET 이 필요 없다.
//
// pb/ocx (.NET 판) 과 CLSID·ProgID("Hwpxpb.Editor")·메서드·이벤트가 같아서 PB 쪽 코드는 그대로 쓴다.
// - 화면: 설치 폴더의 web\ (pb/dist) 를 https://hwpxpb.local/ 로 연다. 네트워크가 필요 없다.
// - PB → 에디터: 아래 메서드. 모두 동기식(메시지를 돌리며 기다림). 결과는 JSON 문자열 또는 bool.
// - 에디터 → PB: Ready / Loaded / ErrorOccurred 이벤트.
// - 지원: Windows 7 SP1 이상 (WebView2 런타임 필요. Windows 7 은 109 가 마지막)
//
// 등록: regsvr32 HwpxEditor.ocx (관리자 권한, 32비트 regsvr32)
#define _ATL_APARTMENT_THREADED
#define _ATL_NO_AUTOMATIC_NAMESPACE
#define _ATL_CSTRING_EXPLICIT_CONSTRUCTORS

#include <sdkddkver.h>
#include <atlbase.h>
#include <atlcom.h>
#include <atlctl.h>
#include <wrl.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <winspool.h>
#include <commdlg.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <cstdlib>
#include <cwctype>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// winspool.h 의 GetDefaultPrinter 매크로가 같은 이름의 메서드를 바꾸지 않게
#undef GetDefaultPrinter

#include "resource.h"
#include "HwpxEditor_i.h"

using namespace ATL;
using Microsoft::WRL::Callback;

namespace {

const wchar_t* const kHost = L"hwpxpb.local";
const wchar_t* const kBusy = L"저장 확인 창이 열려 있습니다 (사용자 응답을 기다리는 중)";
const UINT WM_HWPX_EVENTS = WM_APP + 0x48;

std::wstring Str(BSTR b) { return b ? std::wstring(b, SysStringLen(b)) : std::wstring(); }
BSTR Bstr(const std::wstring& s) { return SysAllocStringLen(s.data(), static_cast<UINT>(s.size())); }
VARIANT_BOOL Vb(bool b) { return b ? VARIANT_TRUE : VARIANT_FALSE; }

std::wstring Lower(std::wstring s) {
	for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
	return s;
}

/** JS/JSON 문자열 리터럴 ("...") */
std::wstring Js(const std::wstring& s) {
	std::wstring out = L"\"";
	for (wchar_t c : s) {
		switch (c) {
		case L'"': out += L"\\\""; break;
		case L'\\': out += L"\\\\"; break;
		case L'\n': out += L"\\n"; break;
		case L'\r': out += L"\\r"; break;
		case L'\t': out += L"\\t"; break;
		default:
			if (c < 0x20 || c == 0x2028 || c == 0x2029) {
				wchar_t buf[8];
				swprintf_s(buf, L"\\u%04x", static_cast<unsigned>(c));
				out += buf;
			} else {
				out += c;
			}
		}
	}
	return out + L"\"";
}

/** {"key":"value",...} 에서 문자열 값 하나 (bridge 가 보내는 평평한 JSON 용) */
std::wstring JsonString(const std::wstring& json, const wchar_t* key) {
	std::wstring pat = std::wstring(L"\"") + key + L"\":";
	size_t i = json.find(pat);
	if (i == std::wstring::npos) return L"";
	i += pat.size();
	while (i < json.size() && iswspace(json[i])) i++;
	if (i >= json.size() || json[i] != L'"') return L"";
	std::wstring out;
	for (i++; i < json.size(); i++) {
		wchar_t c = json[i];
		if (c == L'"') break;
		if (c != L'\\' || i + 1 >= json.size()) { out += c; continue; }
		wchar_t e = json[++i];
		switch (e) {
		case L'n': out += L'\n'; break;
		case L'r': out += L'\r'; break;
		case L't': out += L'\t'; break;
		case L'b': out += L'\b'; break;
		case L'f': out += L'\f'; break;
		case L'u':
			if (i + 4 < json.size()) {
				out += static_cast<wchar_t>(wcstoul(json.substr(i + 1, 4).c_str(), nullptr, 16));
				i += 4;
			}
			break;
		default: out += e;
		}
	}
	return out;
}

/** encodeURIComponent 의 반대 (UTF-8) */
std::wstring UrlDecode(const std::wstring& s) {
	std::string bytes;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == L'%' && i + 2 < s.size()) {
			bytes += static_cast<char>(wcstoul(s.substr(i + 1, 2).c_str(), nullptr, 16));
			i += 2;
		} else {
			bytes += static_cast<char>(s[i]);
		}
	}
	if (bytes.empty()) return L"";
	int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
	std::wstring out(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), &out[0], n);
	return out;
}

std::wstring HrText(HRESULT hr) {
	wchar_t buf[32];
	swprintf_s(buf, L" (0x%08X)", static_cast<unsigned>(hr));
	return buf;
}

std::wstring ModuleDir() {
	wchar_t path[MAX_PATH * 2] = {};
	GetModuleFileNameW(_AtlBaseModule.GetModuleInstance(), path, ARRAYSIZE(path));
	std::wstring p = path;
	size_t slash = p.find_last_of(L"\\/");
	return slash == std::wstring::npos ? p : p.substr(0, slash);
}

std::wstring LocalAppData() {
	wchar_t path[MAX_PATH] = {};
	if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path))) return ModuleDir();
	return path;
}

bool FileExists(const std::wstring& p) {
	DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring FileName(const std::wstring& path) {
	size_t slash = path.find_last_of(L"\\/");
	return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool ReadAll(const std::wstring& path, std::vector<BYTE>& data, std::wstring& err) {
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
	if (h == INVALID_HANDLE_VALUE) { err = L"파일을 열 수 없습니다: " + path; return false; }
	LARGE_INTEGER size = {};
	GetFileSizeEx(h, &size);
	data.resize(static_cast<size_t>(size.QuadPart));
	DWORD read = 0;
	BOOL ok = data.empty() || ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &read, nullptr);
	CloseHandle(h);
	if (!ok || read != data.size()) { err = L"파일을 읽을 수 없습니다: " + path; return false; }
	return true;
}

bool WriteAll(const std::wstring& path, const std::vector<BYTE>& data, std::wstring& err) {
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) { err = L"파일을 쓸 수 없습니다: " + path; return false; }
	DWORD written = 0;
	BOOL ok = data.empty() || WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
	CloseHandle(h);
	if (!ok || written != data.size()) { err = L"파일을 쓸 수 없습니다: " + path; return false; }
	return true;
}

std::wstring ToBase64(const std::vector<BYTE>& data) {
	if (data.empty()) return L"";
	DWORD n = 0;
	const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
	CryptBinaryToStringW(data.data(), static_cast<DWORD>(data.size()), flags, nullptr, &n);
	std::wstring out(n, L'\0');
	CryptBinaryToStringW(data.data(), static_cast<DWORD>(data.size()), flags, &out[0], &n);
	out.resize(n);
	return out;
}

bool FromBase64(const std::wstring& b64, std::vector<BYTE>& data) {
	DWORD n = 0;
	if (!CryptStringToBinaryW(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return false;
	data.resize(n);
	return CryptStringToBinaryW(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, data.data(), &n, nullptr, nullptr) != FALSE;
}

std::wstring Mode(BSTR m) {
	std::wstring s = Lower(Str(m));
	return s.empty() ? L"form" : s;
}

std::wstring Sep(BSTR s) {
	std::wstring v = Str(s);
	return v.empty() ? L":" : v;
}

}  // namespace

// ---- WebView2 재사용 ---------------------------------------------------------------
// PB 창을 닫았다 다시 열 때마다 브라우저 프로세스·화면·에디터를 처음부터 시작하지 않도록,
// 같은 프로세스 안에서 다음 두 가지를 공유한다 (만든 UI 스레드 안에서만).
//   1) WebView2 환경: 한 번 만들어 두고 컨트롤마다 다시 쓴다 (브라우저 프로세스가 유지된다)
//   2) 에디터 화면 1개: 창을 닫을 때 새 에디터로 초기화해 숨겨 두었다가, 다음 컨트롤이 가져간다
// 쓰지 않고 남겨 두는 시간은 환경 변수 HWPXPB_KEEP_SECONDS (초, 기본 600). 0 이면 재사용하지 않는다.

class CHwpxEditor;

namespace {

// PC 에 저장하는 설정 (HKCU\Software\hwpxpb)
const wchar_t* const kSettingsKey = L"Software\\hwpxpb";
const wchar_t* const kOcclusionValue = L"OcclusionDetection";

/** 창 가림 감지 설정. 기본 켜짐(1). SetOcclusionDetection 으로 바꾼다 */
bool OcclusionDetectionSetting() {
	CRegKey key;
	DWORD v = 1;
	if (key.Open(HKEY_CURRENT_USER, kSettingsKey, KEY_READ) == ERROR_SUCCESS) {
		DWORD read = 1;
		if (key.QueryDWORDValue(kOcclusionValue, read) == ERROR_SUCCESS) v = read;
	}
	return v != 0;
}

/**
 * WebView2 브라우저 인자 (아래 환경 만들기에서 설명). --disable-features 는 한 번만 써야 한다 (뒤의 것만 적용됨).
 * CalculateNativeWinOcclusion: 창이 가려졌다고 판단하면 그리기를 멈추는 기능. PB 디버거로 멈추거나 한 줄씩 진행할 때
 * 가려짐으로 잡혀 다시 보여도 화면이 비는 일이 있다. 설정(SetOcclusionDetection(false))으로 끌 수 있다.
 */
std::wstring BrowserArgs() {
	std::wstring features = L"msSmartScreenProtection";
	if (!OcclusionDetectionSetting()) features += L",CalculateNativeWinOcclusion";
	return L"--disable-features=" + features + L" --disable-background-networking --disable-component-update --no-first-run";
}

struct View {
	enum State { Starting, InUse, Resetting, Parked };
	CComPtr<ICoreWebView2Environment> env;
	CComPtr<ICoreWebView2Controller> controller;
	CComPtr<ICoreWebView2> web;
	std::wstring folder;           // 이 화면을 연 web 폴더
	CHwpxEditor* owner = nullptr;  // 지금 쓰는 컨트롤 (보관 중이면 null)
	bool broken = false;           // 화면이 열리지 못했거나 프로세스가 죽었다: 다시 쓰지 않는다
	State state = Starting;

	void Destroy() {
		owner = nullptr;
		if (controller) controller->Close();
		controller.Release();
		web.Release();
	}
};

const wchar_t* ViewMimeType(const std::wstring& path) {
	size_t dot = path.find_last_of(L'.');
	std::wstring ext = dot == std::wstring::npos ? L"" : Lower(path.substr(dot));
	if (ext == L".html") return L"text/html; charset=utf-8";
	if (ext == L".js" || ext == L".mjs") return L"text/javascript; charset=utf-8";
	if (ext == L".css") return L"text/css; charset=utf-8";
	if (ext == L".wasm") return L"application/wasm";
	if (ext == L".json") return L"application/json";
	if (ext == L".webmanifest") return L"application/manifest+json";
	if (ext == L".svg") return L"image/svg+xml";
	if (ext == L".png") return L"image/png";
	if (ext == L".ico") return L"image/x-icon";
	if (ext == L".woff2") return L"font/woff2";
	if (ext == L".woff") return L"font/woff";
	if (ext == L".ttf") return L"font/ttf";
	if (ext == L".txt") return L"text/plain; charset=utf-8";
	return L"application/octet-stream";
}

// Parked views still need to serve local assets while no OCX instance owns them.
void ServeViewFile(View& v, ICoreWebView2WebResourceRequestedEventArgs* args) {
	if (!v.env || v.folder.empty()) return;
	CComPtr<ICoreWebView2WebResourceRequest> request;
	LPWSTR uri = nullptr;
	if (FAILED(args->get_Request(&request)) || !request || FAILED(request->get_Uri(&uri)) || !uri) return;
	std::wstring u = uri;
	CoTaskMemFree(uri);
	const std::wstring prefix = std::wstring(L"https://") + kHost + L"/";
	if (u.compare(0, prefix.size(), prefix) != 0) return;
	std::wstring rel = u.substr(prefix.size());
	size_t cut = rel.find_first_of(L"?#");
	if (cut != std::wstring::npos) rel = rel.substr(0, cut);
	rel = UrlDecode(rel);
	for (auto& ch : rel) if (ch == L'/') ch = L'\\';
	if (rel.empty() || rel.back() == L'\\') rel += L"index.html";
	CComPtr<ICoreWebView2WebResourceResponse> response;
	CComPtr<IStream> stream;
	const std::wstring path = v.folder + L"\\" + rel;
	const bool bad = rel.find(L"..") != std::wstring::npos;
	if (!bad && SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream))) {
		const std::wstring headers = std::wstring(L"Content-Type: ") + ViewMimeType(rel) + L"\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-cache";
		v.env->CreateWebResourceResponse(stream, 200, L"OK", headers.c_str(), &response);
	} else if (rel == L"favicon.ico") {
		v.env->CreateWebResourceResponse(nullptr, 204, L"No Content", L"", &response);
	} else {
		v.broken = true;
		v.env->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"Content-Type: text/plain", &response);
	}
	if (response) args->put_Response(response);
}

using EnvDone = std::function<void(HRESULT, ICoreWebView2Environment*)>;

struct Shared {
	CComPtr<ICoreWebView2Environment> env;
	std::wstring dataDir;
	std::wstring fixedDir;
	bool useFixed = false;
	bool configSet = false;
	DWORD thread = 0;  // env 와 보관 화면을 쓰는 스레드 (STA 라서 다른 스레드에서는 쓰지 않는다)
	bool envCreating = false;
	std::vector<EnvDone> waiters;
	std::shared_ptr<View> parked;  // 보관 중인 화면 (최대 1개)
	ULONGLONG parkedAt = 0;
	ULONGLONG lastUse = 0;
	int live = 0;    // 만들어져 있는 컨트롤 수
	int callId = 0;  // 호출 번호는 프로세스 전체에서 겹치지 않게 한다 (보관된 화면의 늦은 응답이 새 호출로 오지 않게)
	HWND host = nullptr;  // 보관 화면의 임시 부모 창 + 유휴 시간 검사 타이머
};

// 프로세스가 끝날 때 해제하지 않는다 (COM 정리 순서 문제를 피하려고)
Shared& S() {
	static Shared* s = new Shared;
	return *s;
}

ULONGLONG KeepMs() {
	static const ULONGLONG v = [] {
		wchar_t buf[32] = {};
		DWORD n = GetEnvironmentVariableW(L"HWPXPB_KEEP_SECONDS", buf, ARRAYSIZE(buf));
		long s = (n > 0 && n < ARRAYSIZE(buf)) ? _wtol(buf) : 600;
		return static_cast<ULONGLONG>(s < 0 ? 0 : s) * 1000;
	}();
	return v;
}

bool Reuse() { return KeepMs() > 0; }

const wchar_t* const kHostClass = L"HwpxpbReuseHost";

// 유휴 시간이 지난 보관 화면·환경을 정리하고, 아무것도 없으면 임시 창도 없앤다
void Tick() {
	Shared& s = S();
	ULONGLONG now = GetTickCount64();
	if (s.parked && now - s.parkedAt >= KeepMs()) {
		s.parked->Destroy();
		s.parked.reset();
		s.lastUse = now;
	}
	if (!s.parked && s.live == 0 && !s.envCreating && s.env && now - s.lastUse >= KeepMs()) s.env.Release();
	if (!s.parked && !s.env && s.live == 0 && !s.envCreating && s.host) {
		KillTimer(s.host, 1);
		DestroyWindow(s.host);
		s.host = nullptr;
		UnregisterClassW(kHostClass, _AtlBaseModule.GetModuleInstance());
	}
}

LRESULT CALLBACK HostProc(HWND h, UINT m, WPARAM w, LPARAM l) {
	if (m == WM_TIMER) {
		Tick();
		return 0;
	}
	return DefWindowProcW(h, m, w, l);
}

HWND EnsureHost() {
	Shared& s = S();
	if (s.host && IsWindow(s.host)) return s.host;
	HINSTANCE inst = _AtlBaseModule.GetModuleInstance();
	WNDCLASSW wc = {};
	wc.lpfnWndProc = HostProc;
	wc.hInstance = inst;
	wc.lpszClassName = kHostClass;
	RegisterClassW(&wc);  // 이미 등록돼 있으면 실패하지만 상관없다
	s.host = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
	if (s.host) SetTimer(s.host, 1, 30000, nullptr);
	return s.host;
}

/**
 * WebView2 환경을 받는다. 재사용이 켜져 있으면 프로세스 안에서 하나만 만들어 나눠 쓴다.
 * done 은 환경이 이미 있으면 바로(동기), 아니면 만들어진 뒤에 불린다.
 */
void GetEnvironment(const std::wstring& fixedDir, bool useFixed, const std::wstring& dataDir, EnvDone done) {
	Shared& s = S();
	DWORD me = GetCurrentThreadId();
	if (Reuse() && (s.env || s.envCreating || s.parked)) {
		if (s.thread != me) {
			done(RPC_E_WRONG_THREAD, nullptr);
			return;
		}
		if (s.configSet && (s.useFixed != useFixed ||
			_wcsicmp(s.fixedDir.c_str(), fixedDir.c_str()) != 0 ||
			_wcsicmp(s.dataDir.c_str(), dataDir.c_str()) != 0)) {
			done(E_INVALIDARG, nullptr);
			return;
		}
	}
	bool share = Reuse() && (s.thread == me || (!s.env && !s.envCreating && !s.parked));
	if (share) {
		s.thread = me;
		if (s.env) {
			CComPtr<ICoreWebView2Environment> env = s.env;
			done(S_OK, env);
			return;
		}
		if (s.envCreating) {
			s.waiters.push_back(done);
			return;
		}
		s.envCreating = true;
		s.dataDir = dataDir;
		s.fixedDir = fixedDir;
		s.useFixed = useFixed;
		s.configSet = true;
		s.lastUse = GetTickCount64();
		s.waiters.push_back(done);
		EnsureHost();
	}

	auto finish = [share, done](HRESULT hr, ICoreWebView2Environment* env) {
		if (!share) {
			done(hr, env);
			return;
		}
		Shared& sh = S();
		sh.envCreating = false;
		if (SUCCEEDED(hr) && env) sh.env = env;
		std::vector<EnvDone> waiting;
		waiting.swap(sh.waiters);
		for (auto& f : waiting) f(hr, env);
	};

	// 폐쇄망·느린 PC 에서 시작을 늦추는 백그라운드 네트워크 기능은 끈다 (평판 검사, 구성요소 업데이트 등).
	// 창 가림 감지는 설정에 따른다 (BrowserArgs)
	auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
	options->put_AdditionalBrowserArguments(BrowserArgs().c_str());

	HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(useFixed ? fixedDir.c_str() : nullptr, dataDir.c_str(), options.Get(),
		Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
			[finish](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
				finish(result, env);
				return S_OK;
			}).Get());
	if (FAILED(hr)) finish(hr, nullptr);
}

// 창을 닫을 때 보관하는 화면에 보내는 초기화 (에디터를 새로 만들고 이전 문서·권한을 비운다)
const wchar_t* const kResetScript =
	L"window.hwpBridge.reset().then(function(s){var o=null;try{o=JSON.parse(s);}catch(e){}"
	L"window.chrome.webview.postMessage(JSON.stringify({event:(o&&o.ok)?'reset':'resetFailed',message:String((o&&o.error)||'')}));})"
	L".catch(function(e){window.chrome.webview.postMessage(JSON.stringify({event:'resetFailed',message:String(e&&e.message||e)}));});";

}  // namespace

// ---- 이벤트 (PB 의 ready / loaded / erroroccurred) -------------------------------

template <class T>
class CProxyHwpxEditorEvents : public IConnectionPointImpl<T, &DIID_IHwpxEditorEvents> {
public:
	/** PB 가 이벤트를 받을 준비(연결)를 했는지 */
	bool HasSink() {
		for (int i = 0; i < this->m_vec.GetSize(); i++)
			if (this->m_vec.GetAt(i)) return true;
		return false;
	}

	// args 는 DISPPARAMS 규칙대로 뒤에서부터
	void FireDispEvent(DISPID id, VARIANT* args, UINT count) {
		std::vector<CComPtr<IUnknown>> sinks;
		for (int i = 0; i < this->m_vec.GetSize(); i++) {
			IUnknown* p = this->m_vec.GetAt(i);
			if (p) sinks.push_back(p);
		}
		for (auto& sink : sinks) {
			CComQIPtr<IDispatch> disp(sink);
			if (!disp) continue;
			DISPPARAMS dp = {args, nullptr, count, 0};
			disp->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &dp, nullptr, nullptr, nullptr);
		}
	}
};

// ---- 컨트롤 -----------------------------------------------------------------------

class ATL_NO_VTABLE CHwpxEditor :
	public CComObjectRootEx<CComSingleThreadModel>,
	public IDispatchImpl<IHwpxEditor, &IID_IHwpxEditor, &LIBID_HwpxpbLib, 1, 0>,
	public IPersistStreamInitImpl<CHwpxEditor>,
	public IOleControlImpl<CHwpxEditor>,
	public IOleObjectImpl<CHwpxEditor>,
	public IOleInPlaceActiveObjectImpl<CHwpxEditor>,
	public IViewObjectExImpl<CHwpxEditor>,
	public IOleInPlaceObjectWindowlessImpl<CHwpxEditor>,
	public IConnectionPointContainerImpl<CHwpxEditor>,
	public CProxyHwpxEditorEvents<CHwpxEditor>,
	public IPersistStorageImpl<CHwpxEditor>,
	public IQuickActivateImpl<CHwpxEditor>,
	public IProvideClassInfo2Impl<&CLSID_HwpxEditorControl, &DIID_IHwpxEditorEvents, &LIBID_HwpxpbLib>,
	public CComCoClass<CHwpxEditor, &CLSID_HwpxEditorControl>,
	public CComControl<CHwpxEditor>
{
public:
	CHwpxEditor() { m_bWindowOnly = TRUE; }

	DECLARE_OLEMISC_STATUS(OLEMISC_RECOMPOSEONRESIZE | OLEMISC_CANTLINKINSIDE | OLEMISC_INSIDEOUT |
		OLEMISC_ACTIVATEWHENVISIBLE | OLEMISC_SETCLIENTSITEFIRST)
	DECLARE_REGISTRY_RESOURCEID(IDR_HWPXEDITOR)
	DECLARE_NOT_AGGREGATABLE(CHwpxEditor)

	BEGIN_COM_MAP(CHwpxEditor)
		COM_INTERFACE_ENTRY(IHwpxEditor)
		COM_INTERFACE_ENTRY(IDispatch)
		COM_INTERFACE_ENTRY(IViewObjectEx)
		COM_INTERFACE_ENTRY(IViewObject2)
		COM_INTERFACE_ENTRY(IViewObject)
		COM_INTERFACE_ENTRY(IOleInPlaceObjectWindowless)
		COM_INTERFACE_ENTRY(IOleInPlaceObject)
		COM_INTERFACE_ENTRY2(IOleWindow, IOleInPlaceObjectWindowless)
		COM_INTERFACE_ENTRY(IOleInPlaceActiveObject)
		COM_INTERFACE_ENTRY(IOleControl)
		COM_INTERFACE_ENTRY(IOleObject)
		COM_INTERFACE_ENTRY(IPersistStreamInit)
		COM_INTERFACE_ENTRY2(IPersist, IPersistStreamInit)
		COM_INTERFACE_ENTRY(IConnectionPointContainer)
		COM_INTERFACE_ENTRY(IQuickActivate)
		COM_INTERFACE_ENTRY(IPersistStorage)
		COM_INTERFACE_ENTRY(IProvideClassInfo)
		COM_INTERFACE_ENTRY(IProvideClassInfo2)
	END_COM_MAP()

	BEGIN_PROP_MAP(CHwpxEditor)
		PROP_DATA_ENTRY("_cx", m_sizeExtent.cx, VT_UI4)
		PROP_DATA_ENTRY("_cy", m_sizeExtent.cy, VT_UI4)
	END_PROP_MAP()

	BEGIN_CONNECTION_POINT_MAP(CHwpxEditor)
		CONNECTION_POINT_ENTRY(DIID_IHwpxEditorEvents)
	END_CONNECTION_POINT_MAP()

	BEGIN_MSG_MAP(CHwpxEditor)
		MESSAGE_HANDLER(WM_CREATE, OnCreate)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnFocus)
		MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
		MESSAGE_HANDLER(WM_TIMER, OnTimer)
		MESSAGE_HANDLER(WM_HWPX_EVENTS, OnHwpxEvents)
		CHAIN_MSG_MAP(CComControl<CHwpxEditor>)
		DEFAULT_REFLECTION_HANDLER()
	END_MSG_MAP()

	DECLARE_VIEW_STATUS(VIEWSTATUS_SOLIDBKGND | VIEWSTATUS_OPAQUE)

	HRESULT OnDraw(ATL_DRAWINFO& di) {
		FillRect(di.hdcDraw, reinterpret_cast<const RECT*>(di.prcBounds), static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
		return S_OK;
	}

	DECLARE_PROTECT_FINAL_CONSTRUCT()
	typedef IDispatchImpl<IHwpxEditor, &IID_IHwpxEditor, &LIBID_HwpxpbLib, 1, 0> DispBase;
	typedef IProvideClassInfo2Impl<&CLSID_HwpxEditorControl, &DIID_IHwpxEditorEvents, &LIBID_HwpxpbLib> ClassInfoBase;

	// 형식 정보(typelib)를 레지스트리 대신 OCX 파일에서 직접 읽는다.
	// 등록/해제를 여러 번 하거나 폴더를 옮겨 레지스트리의 typelib 경로가 어긋나도 속성·메서드 호출이 되게 한다.
	HRESULT FinalConstruct() {
		if (!DispBase::_tih.m_pInfo || !ClassInfoBase::_tih.m_pInfo) {
			wchar_t path[MAX_PATH * 2] = {};
			GetModuleFileNameW(_AtlBaseModule.GetModuleInstance(), path, ARRAYSIZE(path));
			CComPtr<ITypeLib> lib;
			if (SUCCEEDED(LoadTypeLibEx(path, REGKIND_NONE, &lib)) && lib) {
				if (!DispBase::_tih.m_pInfo) lib->GetTypeInfoOfGuid(IID_IHwpxEditor, &DispBase::_tih.m_pInfo);
				if (!ClassInfoBase::_tih.m_pInfo) lib->GetTypeInfoOfGuid(CLSID_HwpxEditorControl, &ClassInfoBase::_tih.m_pInfo);
			}
		}
		S().live++;
		// 브라우저 프로세스를 미리 띄운다 (PB 가 컨트롤 창을 만드는 동안 함께 진행)
		StartEnvironment();
		return S_OK;
	}
	void FinalRelease() {
		CloseWebView();
		Shared& s = S();
		if (s.live > 0) s.live--;
		s.lastUse = GetTickCount64();
	}

	// ---- PB 에서 부르는 메서드 ----------------------------------------------------

	/** mode: "form"(작성, 기본) / "edit"(편집, AllowEdit 필요) / "view"(보기, 읽기 전용). "작성"/"편집"/"보기" 도 됨 */
	STDMETHOD(Open)(BSTR path, BSTR mode, VARIANT_BOOL* result) {
		std::vector<BYTE> data;
		std::wstring err;
		if (!ReadAll(Str(path), data, err)) return Ret(result, Fail(err));
		CComBSTR b64(ToBase64(data).c_str());
		CComBSTR name(FileName(Str(path)).c_str());
		return OpenBase64(b64, name, mode, result);
	}

	STDMETHOD(OpenBase64)(BSTR base64, BSTR fileName, BSTR mode, VARIANT_BOOL* result) {
		// 이전에 닫은 문서(ClosedDocumentBase64)는 새 문서를 열면 버린다 (큰 문서를 계속 들고 있지 않게)
		m_closedDoc.clear();
		m_closeResult.clear();
		std::wstring name = Str(fileName);
		if (name.empty()) name = L"document.hwpx";
		return Ret(result, Call(L"open", {Js(Str(base64)), Js(name), Js(Mode(mode))}).ok);
	}

	STDMETHOD(SetMode)(BSTR mode, VARIANT_BOOL* result) {
		return Ret(result, Call(L"setMode", {Js(Mode(mode))}).ok);
	}

	STDMETHOD(GetSchema)(BSTR* result) { return Ret(result, Call(L"getSchema", {}).Json()); }

	STDMETHOD(SetFields)(BSTR valuesJson, BSTR comboSep, BSTR* result) {
		std::wstring v = Str(valuesJson);
		return Ret(result, Call(L"setFields", {Js(v.empty() ? L"{}" : v), Js(Sep(comboSep))}).Json());
	}

	STDMETHOD(GetFields)(BSTR comboSep, BSTR* result) { return Ret(result, Call(L"getFields", {Js(Sep(comboSep))}).Json()); }

	STDMETHOD(SaveAs)(BSTR path, BSTR comboSep, VARIANT_BOOL* result) {
		Result r = Call(L"getDocument", {Js(Sep(comboSep))}, L"function(o){return o.hwpx||''}");
		if (!r.ok || r.payload.empty()) return Ret(result, false);
		std::vector<BYTE> data;
		if (!FromBase64(r.payload, data)) return Ret(result, Fail(L"문서 내용을 풀 수 없습니다"));
		std::wstring err;
		return Ret(result, WriteAll(Str(path), data, err) || Fail(err));
	}

	STDMETHOD(GetDocumentBase64)(BSTR comboSep, BSTR* result) {
		Result r = Call(L"getDocument", {Js(Sep(comboSep))}, L"function(o){return o.hwpx||''}");
		return Ret(result, r.ok ? r.payload : L"");
	}

	STDMETHOD(SavePdf)(BSTR path, VARIANT_BOOL* result) {
		if (!Call(L"preparePrint", {}).ok) return Ret(result, false);
		CComQIPtr<ICoreWebView2_7> w7(m_web);
		CComPtr<ICoreWebView2PrintSettings> settings;
		if (!w7 || !NewPrintSettings(settings)) return Ret(result, Fail(L"이 WebView2 런타임은 PDF 저장을 지원하지 않습니다"));
		bool done = false, ok = false;
		std::wstring file = Str(path);
		HRESULT hr = w7->PrintToPdf(file.c_str(), settings,
			Callback<ICoreWebView2PrintToPdfCompletedHandler>([&done, &ok](HRESULT code, BOOL success) -> HRESULT {
				ok = SUCCEEDED(code) && success;
				done = true;
				return S_OK;
			}).Get());
		if (FAILED(hr)) return Ret(result, Fail(L"PDF 저장 실패" + HrText(hr)));
		if (!Wait([&done] { return done; })) return Ret(result, Fail(L"PDF 저장 시간 초과"));
		return Ret(result, ok || Fail(L"PDF 저장 실패: " + file));
	}

	STDMETHOD(get_LastError)(BSTR* value) { return Ret(value, m_lastError); }
	STDMETHOD(get_IsReady)(VARIANT_BOOL* value) { return Ret(value, m_ready); }
	/** 지금 단계 (준비가 안 될 때 어디서 멈췄는지 보는 용도) */
	STDMETHOD(get_Status)(BSTR* value) { return Ret(value, m_status); }
	/** 쓰는 WebView2 런타임 버전 */
	STDMETHOD(get_BrowserVersion)(BSTR* value) { return Ret(value, m_browserVersion); }
	STDMETHOD(get_StartupTimes)(BSTR* value) { return Ret(value, StartupTimes()); }
	STDMETHOD(get_TimeoutSeconds)(long* value) {
		if (!value) return E_POINTER;
		*value = m_timeout;
		return S_OK;
	}
	STDMETHOD(put_TimeoutSeconds)(long value) {
		m_timeout = value > 0 ? value : 60;
		return S_OK;
	}
	STDMETHOD(get_WebFolder)(BSTR* value) { return Ret(value, m_webFolder); }
	STDMETHOD(put_WebFolder)(BSTR value) {
		m_webFolder = Str(value);
		return S_OK;
	}
	STDMETHOD(get_PdfLandscape)(VARIANT_BOOL* value) { return Ret(value, m_landscape); }
	STDMETHOD(put_PdfLandscape)(VARIANT_BOOL value) {
		m_landscape = value != VARIANT_FALSE;
		return S_OK;
	}
	// 편집 권한자에게 작성 모드에서도 원래 메뉴·도구 모음을 보여 줄지 (권한 없는 사용자에게는 항상 숨김)
	STDMETHOD(get_ShowMenu)(VARIANT_BOOL* value) { return Ret(value, m_showMenu); }
	STDMETHOD(put_ShowMenu)(VARIANT_BOOL value) {
		m_showMenu = value != VARIANT_FALSE;
		if (m_ready) Call(L"setShowMenu", {m_showMenu ? L"true" : L"false"});
		return S_OK;
	}
	// 누름틀 묶음(이름 컬럼__x) 값을 잇고 나누는 구분자. 기본 "|", "" 이면 기본값
	STDMETHOD(get_GroupSep)(BSTR* value) { return Ret(value, m_groupSep); }
	STDMETHOD(put_GroupSep)(BSTR value) {
		m_groupSep = Str(value);
		if (m_groupSep.empty()) m_groupSep = L"|";
		if (m_ready) Call(L"setGroupSep", {Js(m_groupSep)});
		return S_OK;
	}
	STDMETHOD(get_AllowEdit)(VARIANT_BOOL* value) { return Ret(value, m_allowEdit); }
	STDMETHOD(put_AllowEdit)(VARIANT_BOOL value) {
		m_allowEdit = value != VARIANT_FALSE;
		if (m_ready) Call(L"setPermission", {m_allowEdit ? L"true" : L"false"});
		return S_OK;
	}

	STDMETHOD(GetFieldValue)(BSTR column, BSTR comboSep, BSTR* result) {
		std::wstring post = L"function(o){var v=(o.values||{})[" + Js(Str(column)) + L"];return v==null?'':String(v);}";
		Result r = Call(L"getFields", {Js(Sep(comboSep))}, post);
		return Ret(result, r.ok ? r.payload : L"");
	}

	STDMETHOD(SetFieldValue)(BSTR column, BSTR value, BSTR comboSep, VARIANT_BOOL* result) {
		std::wstring values = L"{" + Js(Str(column)) + L":" + Js(Str(value)) + L"}";
		Result r = Call(L"setFields", {Js(values), Js(Sep(comboSep))}, L"function(o){return o.applied&&o.applied.length?'1':'0'}");
		return Ret(result, r.ok && r.payload == L"1");
	}

	/** "컬럼\t값" 줄 목록. DataWindow ImportString 으로 바로 넣을 수 있다. 값의 줄바꿈·탭은 \n, \t 두 글자로 바꾼다 */
	STDMETHOD(GetFieldsTsv)(BSTR comboSep, BSTR* result) {
		const wchar_t* post = LR"(function(o){var s='',v=o.values||{};for(var k in v){s+=k+'\t'+String(v[k]).replace(/\r\n/g,'\n').replace(/\n/g,'\\n').replace(/\t/g,'\\t')+'\r\n';}return s;})";
		Result r = Call(L"getFields", {Js(Sep(comboSep))}, post);
		return Ret(result, r.ok ? r.payload : L"");
	}

	/** DB 컬럼 이름을 탭으로 이어서. order = "document"(문서 순서) | "created"(개체를 넣은 순서) */
	STDMETHOD(GetColumns)(BSTR order, BSTR* result) {
		std::wstring o = Str(order);
		Result r = Call(L"getColumns", {Js(o.empty() ? L"document" : o)}, L"function(o){return (o.columns||[]).join('\\t')}");
		return Ret(result, r.ok ? r.payload : L"");
	}

	STDMETHOD(GetTable)(BSTR* result) {
		Result r = Call(L"getSchema", {}, L"function(o){return o.table||''}");
		return Ret(result, r.ok ? r.payload : L"");
	}

	/** 에디터에 열지 않고 파일의 테이블명(dbtable=)만 읽는다. 열려 있는 문서는 그대로 */
	STDMETHOD(GetTableFromFile)(BSTR path, BSTR* result) {
		std::vector<BYTE> data;
		std::wstring err;
		if (!ReadAll(Str(path), data, err)) {
			Fail(err);
			return Ret(result, L"");
		}
		Result r = Call(L"tableOf", {Js(ToBase64(data))}, L"function(o){return o.table||''}");
		return Ret(result, r.ok ? r.payload : L"");
	}

	/** true = 편집(edit, AllowEdit 필요), false = 작성(form). SetMode("edit"/"form") 과 같다 */
	STDMETHOD(SetEditMode)(VARIANT_BOOL edit, VARIANT_BOOL* result) {
		return Ret(result, Call(L"setMode", {Js(edit != VARIANT_FALSE ? L"edit" : L"form")}).ok);
	}

	/**
	 * 문서 닫기: 빈 화면으로 바꾼다. 권한·모드·키 설정은 그대로. 다시 Open 하기 전까지 값 읽기·저장·인쇄는 실패.
	 * askSave = false: 묻지 않고 저장 없이 닫는다.
	 * askSave = true: 사용자가 고쳤으면 에디터 화면에 "저장할까요?" (예/아니오/취소) 를 띄운다.
	 *   결과는 CloseResult. "save" 면 ClosedDocumentBase64 / SaveClosedDocument 로 저장한다.
	 *   취소하면 false (문서는 그대로, LastError 는 빈 문자열). 사용자가 답할 때까지 TimeoutSeconds 없이 기다린다.
	 */
	STDMETHOD(CloseDocument)(VARIANT_BOOL askSave, VARIANT_BOOL* result) {
		// 저장 확인 창이 이미 떠 있다 (그 창을 기다리는 동안 PB 단추로 다시 부름). 바깥 호출의 상태는 건드리지 않는다
		if (m_waitForever) return Ret(result, Fail(kBusy));
		bool ask = askSave != VARIANT_FALSE;
		m_closeResult.clear();
		m_closedDoc.clear();
		m_lastError.clear();
		if (ask) m_waitForever = true;
		Result r = Call(L"close", {ask ? L"true" : L"false"},
			L"function(o){return (o.closed?(o.save?'save':'nosave'):'cancel')+'|'+(o.document||'')}");
		m_waitForever = false;
		if (!r.ok) return Ret(result, false);
		size_t bar = r.payload.find(L'|');
		m_closeResult = r.payload.substr(0, bar);
		if (bar != std::wstring::npos) m_closedDoc = r.payload.substr(bar + 1);
		if (m_closeResult != L"cancel") QueueEvent(4, m_closeResult);
		return Ret(result, m_closeResult != L"cancel");
	}

	STDMETHOD(get_CloseResult)(BSTR* value) { return Ret(value, m_closeResult); }
	STDMETHOD(get_ClosedDocumentBase64)(BSTR* value) { return Ret(value, m_closedDoc); }

	/** CloseResult 가 "save" 일 때 닫은 문서를 파일로 저장한다 */
	STDMETHOD(SaveClosedDocument)(BSTR path, VARIANT_BOOL* result) {
		if (m_closedDoc.empty()) return Ret(result, Fail(L"저장할 문서가 없습니다 (CloseResult 가 save 가 아닙니다)"));
		std::vector<BYTE> data;
		if (!FromBase64(m_closedDoc, data)) return Ret(result, Fail(L"문서 내용을 풀 수 없습니다"));
		std::wstring err;
		return Ret(result, WriteAll(Str(path), data, err) || Fail(err));
	}

	/** 사용자가 문서를 고쳤는지 (값 대입 SetFields 는 고침으로 치지 않는다) */
	STDMETHOD(IsModified)(VARIANT_BOOL* result) {
		Result r = Call(L"isModified", {}, L"function(o){return o.modified?'1':'0'}");
		return Ret(result, r.ok && r.payload == L"1");
	}

	/** 좌우 여백을 뺀 본문 폭을 화면 폭에 맞춘다 (세로는 스크롤) */
	STDMETHOD(FitWidth)(VARIANT_BOOL* result) {
		return Ret(result, Call(L"fitWidth", {}).ok);
	}

	STDMETHOD(get_AutoFit)(VARIANT_BOOL* value) { return Ret(value, m_autoFit); }
	STDMETHOD(put_AutoFit)(VARIANT_BOOL value) {
		m_autoFit = value != VARIANT_FALSE;
		if (m_ready) Call(L"setAutoFit", {m_autoFit ? L"true" : L"false"});
		return S_OK;
	}

	/**
	 * 에디터 단축키(Ctrl·Alt 조합, F1~F24) 잠금. 글자 입력·방향키·Tab·Enter 와 양식 이동 키는 그대로.
	 * allow: 잠금 중에도 허용할 키를 쉼표로 (예: "Ctrl+C,Ctrl+V,Ctrl+Z"). "" 이면 허용 키 없음
	 */
	STDMETHOD(SetShortcutLockModes)(VARIANT_BOOL on, BSTR allow, VARIANT_BOOL* result) {
		bool lock = on != VARIANT_FALSE;
		std::wstring keys = Str(allow);
		if (!Call(L"setShortcutLockModes", {lock ? L"true" : L"false", Js(keys)}).ok) return Ret(result, false);
		m_shortcutLock = lock;
		m_shortcutAllow = keys;
		return Ret(result, true);
	}
	STDMETHOD(GetShortcutLockModes)(VARIANT_BOOL* result) { return Ret(result, m_shortcutLock); }

	/**
	 * 창 가림 감지 켜기/끄기 (기본 켜짐). PC 에 저장되고, 브라우저 인자라서 다음 실행부터 적용된다
	 * (같은 프로세스의 에디터는 처음 만든 WebView2 를 함께 쓴다). 디버거로 멈출 때 화면이 비면 끈다.
	 */
	STDMETHOD(SetOcclusionDetection)(VARIANT_BOOL on, VARIANT_BOOL* result) {
		CRegKey key;
		LONG rc = key.Create(HKEY_CURRENT_USER, kSettingsKey);
		if (rc == ERROR_SUCCESS) rc = key.SetDWORDValue(kOcclusionValue, on != VARIANT_FALSE ? 1 : 0);
		if (rc != ERROR_SUCCESS) {
			Fail(L"설정을 저장하지 못했습니다" + HrText(HRESULT_FROM_WIN32(rc)));
			return Ret(result, false);
		}
		return Ret(result, true);
	}
	STDMETHOD(GetOcclusionDetection)(VARIANT_BOOL* result) { return Ret(result, OcclusionDetectionSetting()); }

	/** 복구용 자동 저장. 기본 true. 바꾼 값은 PC 에 저장되어 다음 실행에도 쓰인다 (끄면 남은 복구본도 지움) */
	STDMETHOD(get_RecoveryEnabled)(VARIANT_BOOL* value) {
		if (!m_recoverySet && m_ready) {
			Result r = Call(L"getRecovery", {}, L"function(o){return o.recovery?'1':'0'}");
			if (r.ok) return Ret(value, r.payload == L"1");
		}
		return Ret(value, m_recovery);
	}
	STDMETHOD(put_RecoveryEnabled)(VARIANT_BOOL value) {
		m_recovery = value != VARIANT_FALSE;
		m_recoverySet = true;
		if (m_ready) Call(L"setRecovery", {m_recovery ? L"true" : L"false"});
		return S_OK;
	}

	/** 지금 모드: form | edit | view */
	STDMETHOD(GetMode)(BSTR* result) {
		Result r = Call(L"getPermission", {}, L"function(o){return o.mode||''}");
		return Ret(result, r.ok ? r.payload : L"");
	}

	/** 인쇄 대화상자(미리보기)를 띄운다. 프린터·매수·쪽 범위는 사용자가 고른다 */
	STDMETHOD(Print)(VARIANT_BOOL* result) {
		if (!Call(L"preparePrint", {}).ok) return Ret(result, false);
		CComQIPtr<ICoreWebView2_16> w16(m_web);
		if (!w16) return Ret(result, Fail(L"이 WebView2 런타임은 인쇄 대화상자를 지원하지 않습니다 (109 이상 필요)"));
		HRESULT hr = w16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
		return Ret(result, SUCCEEDED(hr) || Fail(L"인쇄 대화상자를 열 수 없습니다" + HrText(hr)));
	}

	/** 대화상자 없이 바로 인쇄. printerName 이 빈 문자열이면 기본 프린터 */
	/**
	 * 대화상자 없이 바로 인쇄. printerName 이 "" 이거나, 이 PC 에 없는 프린터이거나, 쓸 수 없는 프린터면
	 * Windows 기본 프린터로 인쇄한다.
	 */
	STDMETHOD(PrintTo)(BSTR printerName, long copies, VARIANT_BOOL* result) {
		if (!Call(L"preparePrint", {}).ok) return Ret(result, false);
		CComQIPtr<ICoreWebView2_16> w16(m_web);
		CComPtr<ICoreWebView2PrintSettings> probe;
		if (!w16 || !NewPrintSettings(probe)) return Ret(result, Fail(L"이 WebView2 런타임은 바로 인쇄를 지원하지 않습니다 (109 이상 필요)"));
		std::wstring printer = Str(printerName);
		if (!printer.empty() && !PrinterInstalled(printer)) printer.clear();  // 없는 프린터 → 기본 프린터
		HRESULT code = S_OK;
		COREWEBVIEW2_PRINT_STATUS status = PrintOnce(w16, printer, copies, code);
		if (status == COREWEBVIEW2_PRINT_STATUS_PRINTER_UNAVAILABLE && !printer.empty()) {
			printer.clear();  // 설치는 됐지만 쓸 수 없는 프린터 → 기본 프린터로 한 번 더
			status = PrintOnce(w16, printer, copies, code);
		}
		if (SUCCEEDED(code) && status == COREWEBVIEW2_PRINT_STATUS_SUCCEEDED) return Ret(result, true);
		if (status == COREWEBVIEW2_PRINT_STATUS_PRINTER_UNAVAILABLE) return Ret(result, Fail(L"기본 프린터를 쓸 수 없습니다"));
		if (FAILED(code) && code != E_ABORT) return Ret(result, Fail(L"인쇄 실패" + HrText(code)));
		return Ret(result, Fail(L"인쇄 실패"));
	}

	/** 한 번 인쇄해 결과 상태를 돌려준다. printer 가 "" 이면 기본 프린터. 시작 실패·시간 초과는 code 에 */
	COREWEBVIEW2_PRINT_STATUS PrintOnce(ICoreWebView2_16* w16, const std::wstring& printer, long copies, HRESULT& code) {
		code = S_OK;
		CComPtr<ICoreWebView2PrintSettings> settings;
		if (!NewPrintSettings(settings)) {
			code = E_FAIL;
			return COREWEBVIEW2_PRINT_STATUS_OTHER_ERROR;
		}
		CComQIPtr<ICoreWebView2PrintSettings2> s2(settings);
		if (s2) {
			if (!printer.empty()) s2->put_PrinterName(printer.c_str());
			s2->put_Copies(copies < 1 ? 1 : copies);
		}
		bool done = false;
		COREWEBVIEW2_PRINT_STATUS status = COREWEBVIEW2_PRINT_STATUS_OTHER_ERROR;
		HRESULT hr = w16->Print(settings,
			Callback<ICoreWebView2PrintCompletedHandler>([&](HRESULT c, COREWEBVIEW2_PRINT_STATUS s) -> HRESULT {
				code = c;
				status = s;
				done = true;
				return S_OK;
			}).Get());
		if (FAILED(hr)) {
			code = hr;
			return COREWEBVIEW2_PRINT_STATUS_OTHER_ERROR;
		}
		if (!Wait([&done] { return done; })) {
			code = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
			return COREWEBVIEW2_PRINT_STATUS_OTHER_ERROR;
		}
		return status;
	}

	/** 설치된 프린터 이름 목록 (로컬 + 네트워크 연결) */
	static std::vector<std::wstring> PrinterNames() {
		std::vector<std::wstring> names;
		DWORD needed = 0, count = 0;
		const DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
		EnumPrintersW(flags, nullptr, 4, nullptr, 0, &needed, &count);
		if (!needed) return names;
		std::vector<BYTE> buf(needed);
		if (EnumPrintersW(flags, nullptr, 4, buf.data(), needed, &needed, &count)) {
			auto* info = reinterpret_cast<PRINTER_INFO_4W*>(buf.data());
			for (DWORD i = 0; i < count; i++) names.push_back(info[i].pPrinterName ? info[i].pPrinterName : L"");
		}
		return names;
	}

	static bool PrinterInstalled(const std::wstring& name) {
		for (auto& n : PrinterNames())
			if (_wcsicmp(n.c_str(), name.c_str()) == 0) return true;
		return false;
	}

	/** Windows 프린터 선택 창. 고른 프린터 이름을 돌려준다 (취소하면 "") */
	STDMETHOD(SelectPrinter)(BSTR* result) {
		std::wstring name;
		long copies = 1;
		ChoosePrinter(name, copies);
		return Ret(result, name);
	}

	/** 프린터 선택 창에서 프린터·매수를 고르게 한 뒤 바로 인쇄. 취소하면 false (LastError 는 비움) */
	STDMETHOD(PrintDialog)(VARIANT_BOOL* result) {
		std::wstring name;
		long copies = 1;
		if (!ChoosePrinter(name, copies)) return Ret(result, false);
		CComBSTR printer(name.c_str());
		return PrintTo(printer, copies, result);
	}

	/** 설치된 프린터 이름 (줄바꿈으로 구분) */
	STDMETHOD(GetPrinters)(BSTR* result) {
		std::wstring names;
		for (auto& n : PrinterNames()) {
			if (!names.empty()) names += L"\n";
			names += n;
		}
		return Ret(result, names);
	}

	STDMETHOD(GetDefaultPrinter)(BSTR* result) {
		DWORD n = 0;
		::GetDefaultPrinterW(nullptr, &n);
		std::wstring name;
		if (n) {
			std::vector<wchar_t> buf(n);
			if (::GetDefaultPrinterW(buf.data(), &n)) name = buf.data();
		}
		return Ret(result, name);
	}

	/**
	 * 양식 입력에서 옮겨 다니는 키. 선택 개체(체크박스·라디오·드롭다운)와 누름틀 각각 다음/이전.
	 * 기본: Ctrl+Tab / Ctrl+Shift+Tab / Tab / Shift+Tab. "" 이면 바꾸지 않고 "none" 이면 끈다.
	 */
	STDMETHOD(SetKeys)(BSTR nextObject, BSTR prevObject, BSTR nextField, BSTR prevField, VARIANT_BOOL* result) {
		std::wstring map;
		auto put = [&map](const wchar_t* name, BSTR key) {
			std::wstring k = Str(key);
			if (k.empty()) return;
			if (Lower(k) == L"none") k.clear();
			if (!map.empty()) map += L",";
			map += Js(name) + L":" + Js(k);
		};
		put(L"nextObject", nextObject);
		put(L"prevObject", prevObject);
		put(L"nextField", nextField);
		put(L"prevField", prevField);
		return Ret(result, Call(L"setKeys", {Js(L"{" + map + L"}")}).ok);
	}

	/** 다음(1)/이전(-1) 선택 개체로 옮긴다. 옮겼으면 true */
	STDMETHOD(MoveObject)(long delta, VARIANT_BOOL* result) {
		return Ret(result, Call(L"moveObject", {delta < 0 ? L"-1" : L"1"}).ok);
	}

private:
	/** PrintDlg 로 프린터·매수를 고른다. 취소하면 false */
	bool ChoosePrinter(std::wstring& name, long& copies) {
		m_lastError.clear();
		PRINTDLGW pd = {sizeof(pd)};
		pd.hwndOwner = m_hWnd ? m_hWnd : ::GetActiveWindow();
		pd.Flags = PD_NOPAGENUMS | PD_NOSELECTION | PD_HIDEPRINTTOFILE | PD_USEDEVMODECOPIESANDCOLLATE;
		pd.nCopies = 1;
		if (!::PrintDlgW(&pd)) {
			DWORD e = ::CommDlgExtendedError();
			if (e) Fail(L"프린터 선택 창을 열 수 없습니다 (" + std::to_wstring(e) + L")");
			return false;
		}
		copies = 1;
		if (pd.hDevNames) {
			if (auto* dn = static_cast<DEVNAMES*>(::GlobalLock(pd.hDevNames))) {
				name = reinterpret_cast<const wchar_t*>(dn) + dn->wDeviceOffset;
				::GlobalUnlock(pd.hDevNames);
			}
			::GlobalFree(pd.hDevNames);
		}
		if (pd.hDevMode) {
			if (auto* dm = static_cast<DEVMODEW*>(::GlobalLock(pd.hDevMode))) {
				if (dm->dmFields & DM_COPIES) copies = dm->dmCopies;
				::GlobalUnlock(pd.hDevMode);
			}
			::GlobalFree(pd.hDevMode);
		}
		return !name.empty();
	}

	struct Result {
		bool ok = false;
		std::wstring error;
		std::wstring payload;
		/** 실패했을 때도 {"ok":false,"error":...} 모양을 돌려준다 */
		std::wstring Json() const {
			if (!payload.empty()) return payload;
			return ok ? L"{\"ok\":true}" : L"{\"ok\":false,\"error\":" + Js(error) + L"}";
		}
	};

	struct PendingEvent {
		DISPID id;
		std::wstring a, b;
	};

	CComPtr<ICoreWebView2Environment> m_env;
	CComPtr<ICoreWebView2Controller> m_controller;
	CComPtr<ICoreWebView2> m_web;
	std::shared_ptr<View> m_view;  // 컨트롤러·화면 묶음. 창을 닫을 때 보관했다가 다른 컨트롤이 가져갈 수 있다
	bool m_reused = false;         // 보관돼 있던 화면을 가져와 썼다
	bool m_waitingReset = false;   // 가져온 화면의 초기화가 끝나기를 기다리는 중
	int m_sinkWaits = 0;           // PB 가 이벤트를 받을 준비를 하기까지 기다린 횟수
	bool m_ready = false;
	bool m_closed = false;
	bool m_envStarted = false;
	std::wstring m_lastError;
	std::wstring m_status = L"컨트롤 창이 아직 만들어지지 않았습니다 (PB 가 컨트롤을 활성화하기 전)";
	std::wstring m_browserVersion;
	long m_timeout = 60;
	std::wstring m_webFolder;
	std::wstring m_folder;  // 실제로 쓰는 web 폴더
	std::wstring m_missing; // 마지막으로 못 찾은 화면 파일
	bool m_landscape = false;
	bool m_allowEdit = false;
	bool m_showMenu = false;
	std::wstring m_groupSep = L"|";
	bool m_autoFit = false;
	bool m_shortcutLock = false;
	std::wstring m_shortcutAllow;   // 잠금 중에도 허용할 키
	bool m_recovery = true;
	bool m_recoverySet = false;   // PB 가 RecoveryEnabled 를 정했는지 (안 정했으면 PC 에 저장된 값을 그대로 쓴다)
	bool m_waitForever = false;   // 저장 확인 창처럼 사용자가 답할 때까지 기다리는 호출
	std::wstring m_closeResult;   // 마지막 CloseDocument 결과: save / nosave / cancel
	std::wstring m_closedDoc;     // CloseResult 가 save 일 때 닫은 문서(base64)
	int m_callDepth = 0;
	std::map<int, Result> m_results;
	std::vector<PendingEvent> m_events;

	static HRESULT Ret(VARIANT_BOOL* out, bool v) {
		if (!out) return E_POINTER;
		*out = Vb(v);
		return S_OK;
	}
	static HRESULT Ret(BSTR* out, const std::wstring& v) {
		if (!out) return E_POINTER;
		*out = Bstr(v);
		return S_OK;
	}

	bool Fail(const std::wstring& message) {
		m_lastError = message;
		if (!m_ready) m_status = L"오류: " + message;
		QueueEvent(3, message);
		return false;
	}

	// PB 이벤트는 WebView2 콜백 밖에서, 진행 중인 호출이 끝난 뒤에 보낸다 (재진입 방지)
	void QueueEvent(DISPID id, const std::wstring& a = L"", const std::wstring& b = L"") {
		m_events.push_back({id, a, b});
		if (IsWindow()) PostMessage(WM_HWPX_EVENTS);
	}

	LRESULT OnHwpxEvents(UINT, WPARAM, LPARAM, BOOL&) {
		if (m_callDepth > 0) return 0;  // 호출이 끝나면 다시 보낸다
		// 재사용한 화면은 Ready 가 창이 만들어지자마자 오므로, PB 가 이벤트를 받을 준비를 할 때까지 (최대 5초) 기다린다
		if (!m_events.empty() && !HasSink() && m_sinkWaits < 100) {
			m_sinkWaits++;
			SetTimer(kEventTimer, 50);
			return 0;
		}
		m_sinkWaits = 0;
		std::vector<PendingEvent> events;
		events.swap(m_events);
		for (auto& e : events) {
			if (e.id == 1) {
				FireDispEvent(1, nullptr, 0);
			} else if (e.id == 4) {
				CComVariant arg(e.a.c_str());
				FireDispEvent(4, &arg, 1);
			} else if (e.id == 2) {
				CComVariant args[2] = {CComVariant(e.b.c_str()), CComVariant(e.a.c_str())};  // table, fileName (역순)
				FireDispEvent(2, args, 2);
			} else {
				CComVariant arg(e.a.c_str());
				FireDispEvent(3, &arg, 1);
			}
		}
		return 0;
	}

	// ---- WebView2 ------------------------------------------------------------------

	LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL& handled) {
		handled = FALSE;
		InitWebView();
		return 0;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL& handled) {
		handled = FALSE;
		Resize();
		return 0;
	}

	LRESULT OnFocus(UINT, WPARAM, LPARAM, BOOL& handled) {
		handled = FALSE;
		if (m_controller) m_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
		return 0;
	}

	LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL& handled) {
		handled = FALSE;
		CloseWebView();
		return 0;
	}

	void Resize() {
		if (!m_controller || !IsWindow()) return;
		RECT rc;
		GetClientRect(&rc);
		m_controller->put_Bounds(rc);
	}

	void CloseWebView() {
		bool parked = Park();  // 창이 아직 있을 때(OnDestroy)만 보관할 수 있다
		m_ready = false;
		m_closed = true;
		m_envStarted = false;
		m_waitingReset = false;
		if (IsWindow()) {
			KillTimer(kResetTimer);
			KillTimer(kEventTimer);
		}
		if (!parked) {
			if (m_view) m_view->Destroy();
			else if (m_controller) m_controller->Close();
		}
		m_view.reset();
		m_controller.Release();
		m_web.Release();
		m_env.Release();
	}

	// ---- 화면 재사용 (자세한 설명은 위의 "WebView2 재사용") ------------------------------

	static const UINT_PTR kResetTimer = 1;
	static const UINT_PTR kEventTimer = 2;

	LRESULT OnTimer(UINT, WPARAM id, LPARAM, BOOL& handled) {
		handled = FALSE;
		if (id == kResetTimer) {
			KillTimer(kResetTimer);
			// 가져온 화면의 초기화가 끝나지 않으면 새 화면으로 시작한다
			if (m_waitingReset && !m_ready) RecoverCold();
			handled = TRUE;
		} else if (id == kEventTimer) {
			KillTimer(kEventTimer);
			PostMessage(WM_HWPX_EVENTS);
			handled = TRUE;
		}
		return 0;
	}

	/** 창을 닫을 때: 에디터를 새로 초기화해 숨겨 두고, 다음 컨트롤이 가져가게 한다. 보관했으면 true */
	bool Park() {
		Shared& s = S();
		if (!Reuse() || !m_view || !m_ready || m_view->broken || !m_controller || !m_web || !IsWindow()) return false;
		if (s.parked || s.thread != GetCurrentThreadId() || m_env.p != s.env.p) return false;
		HWND host = EnsureHost();
		if (!host) return false;
		m_controller->put_IsVisible(FALSE);
		if (FAILED(m_controller->put_ParentWindow(host))) {
			m_controller->put_IsVisible(TRUE);
			return false;
		}
		m_view->owner = nullptr;
		m_view->state = View::Resetting;
		m_web->ExecuteScript(kResetScript, nullptr);
		s.parked = m_view;
		s.parkedAt = s.lastUse = GetTickCount64();
		return true;
	}

	/** 보관 중인 화면이 쓸 수 있으면 가져온다 (같은 스레드, 같은 web 폴더) */
	bool TryAttachParked() {
		Shared& s = S();
		if (!Reuse() || !s.parked || s.thread != GetCurrentThreadId() || !IsWindow() || m_env.p != s.env.p) return false;
		std::wstring want = m_webFolder.empty() ? ModuleDir() + L"\\web" : m_webFolder;
		std::shared_ptr<View> v = s.parked;
		if (v->broken || _wcsicmp(v->folder.c_str(), want.c_str()) != 0) {
			s.parked.reset();  // 쓸 수 없는 화면은 버리고 새로 만든다
			v->Destroy();
			return false;
		}
		s.parked.reset();
		v->owner = this;
		m_view = v;
		m_controller = v->controller;
		m_web = v->web;
		m_folder = v->folder;
		m_reused = true;
		m_tController = m_tPage = GetTickCount64();
		HRESULT parentHr = m_controller->put_ParentWindow(m_hWnd);
		if (FAILED(parentHr)) {
			m_view->Destroy();
			m_view.reset();
			m_controller.Release();
			m_web.Release();
			m_reused = false;
			return false;
		}
		Resize();
		HRESULT visibleHr = m_controller->put_IsVisible(TRUE);
		HRESULT notifyHr = m_controller->NotifyParentWindowPositionChanged();
		if (FAILED(visibleHr) || FAILED(notifyHr)) {
			m_view->Destroy();
			m_view.reset();
			m_controller.Release();
			m_web.Release();
			m_reused = false;
			return false;
		}
		if (v->state == View::Parked) {
			v->state = View::InUse;
			m_status = L"재사용한 화면 설정 중";
			ApplySettings();
		} else {
			// 닫을 때 시작한 초기화가 아직 끝나지 않았다. 끝나면 'reset' 이벤트가 온다
			m_waitingReset = true;
			m_status = L"재사용한 화면 초기화 기다리는 중";
			SetTimer(kResetTimer, 15000);
		}
		return true;
	}

	/** 재사용을 포기하고 새 화면으로 시작한다 (초기화 실패·시간 초과) */
	void RecoverCold() {
		m_waitingReset = false;
		if (IsWindow()) KillTimer(kResetTimer);
		if (m_view) {
			m_view->Destroy();
			m_view.reset();
		}
		m_controller.Release();
		m_web.Release();
		m_reused = false;
		m_status = L"재사용하지 못해 새로 시작합니다";
		CreateControllerCold();
	}

	/**
	 * 에디터가 준비됐을 때: 메뉴·편집 권한을 넘기고, 둘 다 적용된 뒤에야 PB 에 Ready 를 알린다.
	 * ExecuteScript 는 Promise 의 완료를 기다리지 않으므로 JS 가 완료 이벤트(permissionsReady)를 보낸다.
	 */
	void ApplySettings() {
		if (!m_web) return;
		std::wstring script =
			L"window.hwpBridge.setGroupSep(" + Js(m_groupSep) +
			L").then(function(){return window.hwpBridge.setShowMenu(" + (m_showMenu ? L"true" : L"false") +
			L");}).then(function(){return window.hwpBridge.setPermission(" + (m_allowEdit ? L"true" : L"false") +
			L");}).then(function(){return window.hwpBridge.setAutoFit(" + (m_autoFit ? L"true" : L"false") +
			L");}).then(function(){return window.hwpBridge.setShortcutLockModes(" + (m_shortcutLock ? L"true" : L"false") + L"," + Js(m_shortcutAllow) +
			L");})" + (m_recoverySet ? std::wstring(L".then(function(){return window.hwpBridge.setRecovery(") + (m_recovery ? L"true" : L"false") + L");})" : std::wstring()) +
			L".then(function(){window.chrome.webview.postMessage(JSON.stringify({event:'permissionsReady'}));})"
			L".catch(function(e){window.chrome.webview.postMessage(JSON.stringify({event:'permissionError',message:String(e&&e.message||e)}));});";
		m_web->ExecuteScript(script.c_str(), nullptr);
	}

	// 보관 중인 화면(주인 없음)에 오는 메시지: 초기화 결과만 본다
	static void OrphanMessage(View& v, const std::wstring& m) {
		std::wstring ev = JsonString(m, L"event");
		if (ev == L"reset") {
			if (v.state == View::Resetting) v.state = View::Parked;
		} else if (ev == L"resetFailed") {
			v.broken = true;
		}
	}

	// ---- 시작 시간 기록 (Status·StartupTimes 로 보인다) ----
	ULONGLONG m_t0 = GetTickCount64();
	ULONGLONG m_tEnv = 0, m_tController = 0, m_tPage = 0, m_tReady = 0;
	static std::wstring Sec(ULONGLONG from, ULONGLONG to) {
		if (!from || !to || to < from) return L"-";
		wchar_t buf[32];
		swprintf_s(buf, L"%.1f초", (to - from) / 1000.0);
		return buf;
	}
	std::wstring StartupTimes() const {
		return std::wstring(m_reused ? L"재사용, " : L"") + L"런타임 " + Sec(m_t0, m_tEnv) + L", 화면 " + Sec(m_tEnv > m_tController ? m_tEnv : m_tController, m_tPage) +
			L", 에디터 " + Sec(m_tPage, m_tReady) + L", 합계 " + Sec(m_t0, m_tReady);
	}

	// 창이 만들어질 때(OnCreate) 부른다. 런타임(브라우저 프로세스)은 컨트롤이 생길 때 미리 띄워 두고,
	// 창이 생기면 바로 화면을 붙인다.
	void InitWebView() {
		m_closed = false;
		if (!m_envStarted) StartEnvironment();
		else if (m_env && !m_controller) CreateController();
	}

	void StartEnvironment() {
		m_envStarted = true;
		std::wstring base = ModuleDir();
		// 설치 폴더에 webview2\ (고정 버전 런타임)가 있으면 그것을 쓴다. 없으면 PC 에 설치된 런타임
		std::wstring fixed = base + L"\\webview2";
		bool useFixed = FileExists(fixed + L"\\msedgewebview2.exe");
		std::wstring dataDir = LocalAppData() + L"\\hwpxpb\\WebView2";
		CComPtr<IUnknown> keep(GetUnknown());

		LPWSTR version = nullptr;
		HRESULT hv = GetAvailableCoreWebView2BrowserVersionString(useFixed ? fixed.c_str() : nullptr, &version);
		if (FAILED(hv) || !version) {
			Fail(useFixed ? L"webview2 폴더의 런타임을 쓸 수 없습니다: " + fixed + HrText(hv)
			              : L"WebView2 런타임이 설치되어 있지 않습니다 (Windows 7 은 109 버전 설치 또는 webview2 폴더에 고정 버전)" + HrText(hv));
			if (version) CoTaskMemFree(version);
			return;
		}
		m_browserVersion = version;
		CoTaskMemFree(version);
		m_status = L"WebView2 시작 중 (런타임 " + m_browserVersion + (useFixed ? L", 고정 버전)" : L")");

		// 같은 프로세스에 환경이 이미 있으면 그것을 쓴다 (재사용). 없으면 만든다
		GetEnvironment(fixed, useFixed, dataDir, [this, keep](HRESULT result, ICoreWebView2Environment* env) {
			if (!m_envStarted) return;  // 그 사이 닫힘
			if (FAILED(result) || !env) {
				Fail(L"WebView2 초기화 실패: WebView2 런타임이 설치되어 있는지 확인하세요" + HrText(result));
				return;
			}
			m_env = env;
			m_tEnv = GetTickCount64();
			if (IsWindow() && !m_closed) CreateController();
			else m_status = L"WebView2 준비됨, 컨트롤 창을 기다리는 중";
		});
	}

	void CreateController() {
		if (!m_env || m_controller || !IsWindow()) return;
		if (TryAttachParked()) return;
		CreateControllerCold();
	}

	void CreateControllerCold() {
		if (!m_env || m_controller || !IsWindow()) return;
		CComPtr<IUnknown> keep(GetUnknown());
		m_status = L"WebView2 화면 만드는 중";
		HRESULT hr2 = m_env->CreateCoreWebView2Controller(m_hWnd,
			Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
				[this, keep](HRESULT r, ICoreWebView2Controller* controller) -> HRESULT {
					if (m_closed) {
						if (controller) controller->Close();
						return S_OK;
					}
					if (FAILED(r) || !controller) {
						Fail(L"WebView2 초기화 실패" + HrText(r));
						return S_OK;
					}
					m_controller = controller;
					m_tController = GetTickCount64();
					m_controller->get_CoreWebView2(&m_web);
					m_view = std::make_shared<View>();
					m_view->env = m_env;
					m_view->controller = m_controller;
					m_view->web = m_web;
					m_view->owner = this;
					Resize();
					Navigate();
					return S_OK;
				}).Get());
		if (FAILED(hr2)) Fail(L"WebView2 초기화 실패" + HrText(hr2));
	}

	void Navigate() {
		if (!m_web) return;
		CComPtr<ICoreWebView2Settings> settings;
		if (SUCCEEDED(m_web->get_Settings(&settings)) && settings) {
			settings->put_AreDefaultContextMenusEnabled(FALSE);
			settings->put_AreDevToolsEnabled(FALSE);
			settings->put_IsStatusBarEnabled(FALSE);
		}
		CComQIPtr<ICoreWebView2_3> w3(m_web);
		if (!w3) {
			Fail(L"WebView2 런타임이 너무 오래됐습니다");
			return;
		}
		std::wstring folder = m_webFolder.empty() ? ModuleDir() + L"\\web" : m_webFolder;
		if (!FileExists(folder + L"\\index.html")) {
			Fail(L"에디터 화면 폴더가 없습니다: " + folder + L"\\index.html (zip 의 web 폴더를 OCX 옆에 두세요)");
			return;
		}
		// 가상 호스트 매핑(SetVirtualHostNameToFolderMapping) 대신 요청을 직접 받아 파일을 돌려준다.
		// Windows 7 + 109 런타임에서 매핑이 "파일 없음" 페이지를 내는 경우가 있어서, 경로 문제를 Status 로 보이게 한다.
		m_folder = folder;
		if (m_view) m_view->folder = folder;
		// 화면은 컨트롤이 바뀌어도 살아 있을 수 있으므로, 이벤트는 컨트롤이 아니라 View 를 거쳐 지금 주인에게 보낸다
		std::weak_ptr<View> wv = m_view;
		EventRegistrationToken token;
		m_web->AddWebResourceRequestedFilter((std::wstring(L"https://") + kHost + L"/*").c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
		m_web->add_WebResourceRequested(
			Callback<ICoreWebView2WebResourceRequestedEventHandler>(
				[wv](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
					if (auto v = wv.lock()) {
						if (v->owner) v->owner->ServeFile(args);
						else ServeViewFile(*v, args);
					}
					return S_OK;
				}).Get(),
			&token);
		m_web->add_WebMessageReceived(
			Callback<ICoreWebView2WebMessageReceivedEventHandler>(
				[wv](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
					LPWSTR message = nullptr;
					if (SUCCEEDED(args->TryGetWebMessageAsString(&message)) && message) {
						if (auto v = wv.lock()) {
							if (v->owner) v->owner->OnMessage(message);
							else OrphanMessage(*v, message);
						}
						CoTaskMemFree(message);
					}
					return S_OK;
				}).Get(),
			&token);
		// 화면 프로세스가 죽으면 그 화면은 다시 쓰지 않는다
		m_web->add_ProcessFailed(
			Callback<ICoreWebView2ProcessFailedEventHandler>(
				[wv](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
					if (auto v = wv.lock()) {
						v->broken = true;
						if (v->owner) v->owner->Fail(L"WebView2 화면 프로세스가 종료되었습니다");
					}
					return S_OK;
				}).Get(),
			&token);
		// 화면 스크립트 오류를 PB 쪽에서 볼 수 있게 (Status / LastError)
		m_web->AddScriptToExecuteOnDocumentCreated(
			L"(function(){\n"
			L"var top=window.top===window;\n"
			L"// 서비스 워커는 쓰지 않는다 (OCX 는 파일을 직접 넘겨 주므로 캐시가 오히려 방해)\n"
			L"try{if(navigator.serviceWorker){navigator.serviceWorker.register=function(){return new Promise(function(){});};\n"
			L"navigator.serviceWorker.getRegistrations().then(function(rs){rs.forEach(function(r){r.unregister();});});}}catch(e){}\n"
			L"var where=top?'':'[studio] ';\n"
			L"function s(m,post){m=where+String(m);try{var T=window.top;(T.__hwpxErrs=T.__hwpxErrs||[]).push(m);if(T.__hwpxShow)T.__hwpxShow();}catch(e){}\n"
			L"if(post===false)return;try{(window.top.chrome||window.chrome).webview.postMessage(JSON.stringify({event:'jserror',message:m}));}catch(e){}}\n"
			L"window.addEventListener('error',function(e){var t=e.target;\n"
			L"if(t&&t!==window&&(t.src||t.href)){s('파일을 읽지 못함: '+(t.src||t.href));return;}\n"
			L"s((e.message||'error')+' @'+(e.filename||'')+':'+(e.lineno||0));},true);\n"
			L"window.addEventListener('unhandledrejection',function(e){var r=e.reason;s('Promise: '+(r&&(r.stack||r.message)||r));});\n"
			L"// 콘솔 오류도 모은다 (에디터가 잡아서 콘솔에만 남기는 오류)\n"
			L"['error','warn'].forEach(function(k){var o=console[k];console[k]=function(){try{s('console.'+k+': '+Array.prototype.map.call(arguments,function(a){return a&&a.stack?a.stack:(typeof a==='object'?JSON.stringify(a):String(a));}).join(' '),false);}catch(e){}return o.apply(console,arguments);};});\n"
			L"if(!top)return;\n"
			L"var t0=Date.now(),box=null;\n"
			L"function info(){var f=document.querySelector('#editor iframe'),d='없음';\n"
			L"if(f){var st='?',rs='?';try{st=f.contentDocument?f.contentDocument.readyState:'문서 없음';rs=f.contentWindow&&f.contentWindow.rhwpStudio?'있음':'없음';}catch(e){st='접근 불가 '+e.message;}\n"
			L"d=f.src+' / '+st+' / rhwpStudio '+rs;}\n"
			L"return '경과 '+Math.round((Date.now()-t0)/1000)+'초 / hwpBridge '+(window.hwpBridge?'있음':'없음')+' / bridgeReady '+(window.hwpBridgeReady?'예':'아니오')+'\\n편집기 iframe: '+d;}\n"
			L"window.__hwpxShow=function(){if(!box||window.__hwpxReady)return;var errs=window.__hwpxErrs||[];\n"
			L"box.textContent='에디터가 시작되지 않았습니다. 아래 내용을 보내 주세요.\\n'+navigator.userAgent+'\\n'+info()+'\\n'+(errs.length?errs.slice(-30).join('\\n'):'(스크립트 오류 없음)');};\n"
			L"// 20초 안에 준비되지 않으면 원인을 화면에 직접 보여 주고, 이후 2초마다 갱신한다\n"
			L"setTimeout(function(){if(window.__hwpxReady)return;box=document.createElement('pre');\n"
			L"box.style.cssText='position:fixed;left:0;top:0;right:0;z-index:2147483647;margin:0;padding:10px;background:#fff3f3;color:#b42318;font:12px/1.5 monospace;white-space:pre-wrap;word-break:break-all;border-bottom:2px solid #b42318;max-height:80%;overflow:auto;user-select:text';\n"
			L"(document.body||document.documentElement).appendChild(box);window.__hwpxShow();\n"
			L"var iv=setInterval(function(){if(window.__hwpxReady){clearInterval(iv);box.remove();return;}window.__hwpxShow();},2000);},20000);\n"
			L"})();\n",
			nullptr);
		m_web->add_NavigationCompleted(
			Callback<ICoreWebView2NavigationCompletedEventHandler>(
				[wv](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
					auto v = wv.lock();
					if (!v) return S_OK;
					BOOL ok = FALSE;
					args->get_IsSuccess(&ok);
					COREWEBVIEW2_WEB_ERROR_STATUS st = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
					if (!ok) {
						args->get_WebErrorStatus(&st);
						v->broken = true;
					}
					if (v->owner) v->owner->OnNavigationCompleted(ok != FALSE, st);
					return S_OK;
				}).Get(),
			&token);
		m_status = L"에디터 화면 여는 중: " + folder;
		// RecoveryEnabled 를 화면을 열기 전에 정했으면 주소로 넘긴다. 에디터는 시작하자마자 복구를 묻기 때문
		std::wstring url = std::wstring(L"https://") + kHost + L"/index.html";
		if (m_recoverySet) url += m_recovery ? L"?recovery=1" : L"?recovery=0";
		m_web->Navigate(url.c_str());
	}

	void OnNavigationCompleted(bool ok, COREWEBVIEW2_WEB_ERROR_STATUS st) {
		if (ok) {
			if (!m_ready) {
				m_tPage = GetTickCount64();
				m_status = L"화면 열림, 에디터 시작 중";
			}
		} else {
			Fail(L"에디터 화면을 열지 못했습니다 (WebErrorStatus " + std::to_wstring(static_cast<int>(st)) + L")" +
			     (m_missing.empty() ? L"" : L" 못 찾은 파일: " + m_missing));
		}
	}

	static const wchar_t* MimeType(const std::wstring& path) {
		static const struct { const wchar_t* ext; const wchar_t* type; } types[] = {
			{L".html", L"text/html; charset=utf-8"}, {L".js", L"text/javascript; charset=utf-8"},
			{L".mjs", L"text/javascript; charset=utf-8"}, {L".css", L"text/css; charset=utf-8"},
			{L".wasm", L"application/wasm"}, {L".json", L"application/json"},
			{L".webmanifest", L"application/manifest+json"}, {L".svg", L"image/svg+xml"},
			{L".png", L"image/png"}, {L".ico", L"image/x-icon"}, {L".woff2", L"font/woff2"},
			{L".woff", L"font/woff"}, {L".ttf", L"font/ttf"}, {L".txt", L"text/plain; charset=utf-8"},
		};
		size_t dot = path.find_last_of(L'.');
		if (dot != std::wstring::npos) {
			std::wstring ext = path.substr(dot);
			for (auto& c : ext) c = static_cast<wchar_t>(towlower(c));
			for (auto& t : types)
				if (ext == t.ext) return t.type;
		}
		return L"application/octet-stream";
	}

	void ServeFile(ICoreWebView2WebResourceRequestedEventArgs* args) {
		if (!m_env) return;
		CComPtr<ICoreWebView2WebResourceRequest> request;
		LPWSTR uri = nullptr;
		if (FAILED(args->get_Request(&request)) || !request || FAILED(request->get_Uri(&uri)) || !uri) return;
		std::wstring u = uri;
		CoTaskMemFree(uri);
		std::wstring prefix = std::wstring(L"https://") + kHost + L"/";
		if (u.compare(0, prefix.size(), prefix) != 0) return;
		std::wstring rel = u.substr(prefix.size());
		size_t cut = rel.find_first_of(L"?#");
		if (cut != std::wstring::npos) rel = rel.substr(0, cut);
		rel = UrlDecode(rel);
		for (auto& c : rel)
			if (c == L'/') c = L'\\';
		// 폴더 주소(예: /studio/)는 그 안의 index.html
		if (rel.empty() || rel.back() == L'\\') rel += L"index.html";
		CComPtr<ICoreWebView2WebResourceResponse> response;
		CComPtr<IStream> stream;
		std::wstring path = m_folder + L"\\" + rel;
		bool bad = rel.find(L"..") != std::wstring::npos;
		if (!bad && SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream))) {
			std::wstring headers = std::wstring(L"Content-Type: ") + MimeType(rel) + L"\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-cache";
			m_env->CreateWebResourceResponse(stream, 200, L"OK", headers.c_str(), &response);
		} else if (rel == L"favicon.ico") {
			// 브라우저가 자동으로 찾는 아이콘. 없어도 되므로 상태에 남기지 않는다
			m_env->CreateWebResourceResponse(nullptr, 204, L"No Content", L"", &response);
		} else {
			m_missing = path;
			if (!m_ready) m_status = L"화면 파일을 찾지 못했습니다: " + path;
			m_env->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"Content-Type: text/plain", &response);
		}
		if (response) args->put_Response(response);
	}

	void OnMessage(const std::wstring& m) {
		// 호출 결과: R<id>|<ok 1/0>|<encodeURIComponent(error)>|<payload>
		if (!m.empty() && m[0] == L'R') {
			size_t p1 = m.find(L'|');
			size_t p2 = p1 == std::wstring::npos ? p1 : m.find(L'|', p1 + 1);
			size_t p3 = p2 == std::wstring::npos ? p2 : m.find(L'|', p2 + 1);
			if (p3 == std::wstring::npos) return;
			Result r;
			r.ok = m.substr(p1 + 1, p2 - p1 - 1) == L"1";
			r.error = UrlDecode(m.substr(p2 + 1, p3 - p2 - 1));
			r.payload = m.substr(p3 + 1);
			m_results[_wtoi(m.substr(1, p1 - 1).c_str())] = r;
			return;
		}
		// bridge.js 의 이벤트: {"event":"ready"} 등
		std::wstring ev = JsonString(m, L"event");
		if (ev == L"ready") {
			// 새로 시작한 화면의 에디터가 준비됐다. 권한 적용이 끝나면 permissionsReady 가 온다
			if (m_view) m_view->state = View::InUse;
			ApplySettings();
		} else if (ev == L"reset") {
			// 가져온 화면의 초기화(새 에디터)가 끝났다
			if (m_waitingReset) {
				m_waitingReset = false;
				KillTimer(kResetTimer);
				if (m_view) m_view->state = View::InUse;
				m_status = L"재사용한 화면 설정 중";
				ApplySettings();
			}
		} else if (ev == L"resetFailed") {
			if (m_waitingReset) RecoverCold();
		} else if (ev == L"permissionsReady") {
			// 메뉴·권한이 적용된 뒤에만 PB 에 Ready 를 알린다
			if (!m_ready) {
				m_web->ExecuteScript(L"window.__hwpxReady=true", nullptr);
				m_ready = true;
				m_tReady = GetTickCount64();
				m_status = L"준비됨 (" + StartupTimes() + L")";
				QueueEvent(1);
			}
		} else if (ev == L"permissionError") {
			Fail(L"권한 초기화 실패: " + JsonString(m, L"message"));
		} else if (ev == L"jserror") {
			std::wstring msg = L"화면 스크립트 오류: " + JsonString(m, L"message");
			if (m_ready) {
				m_lastError = msg;
			} else {
				Fail(msg);
			}
		} else if (ev == L"loaded") {
			QueueEvent(2, JsonString(m, L"fileName"), JsonString(m, L"table"));
		}
	}

	/**
	 * window.hwpBridge.method(args) 를 부르고 결과를 기다린다. args 는 JS 식(문자열은 Js() 로 감쌀 것).
	 * post 를 주면 결과 객체 o 에 그 JS 함수를 적용한 문자열을 payload 로 받는다. 없으면 결과 JSON 그대로.
	 */
	Result Call(const wchar_t* method, std::initializer_list<std::wstring> args, const std::wstring& post = L"") {
		Result r;
		// 저장 확인 창(CloseDocument(true))이 사용자 답을 기다리는 동안 PB 가 부른 다른 호출은 받지 않는다
		if (m_waitForever && m_callDepth > 0) {
			r.error = kBusy;
			Fail(r.error);
			return r;
		}
		if (!m_ready || !m_web) {
			r.error = L"에디터가 아직 준비되지 않았습니다 (Ready 이벤트 후 호출하세요)";
			Fail(r.error);
			return r;
		}
		int id = ++S().callId;  // 프로세스 전체에서 겹치지 않는 번호
		std::wstring argList;
		for (auto& a : args) {
			if (!argList.empty()) argList += L",";
			argList += a;
		}
		std::wstring sid = std::to_wstring(id);
		std::wstring script =
			L"(function(){"
			L"function send(ok,err,out){window.chrome.webview.postMessage('R" + sid + L"|'+(ok?'1':'0')+'|'+encodeURIComponent(err||'')+'|'+(out==null?'':out));}"
			L"var P=" + (post.empty() ? std::wstring(L"null") : post) + L";"
			L"try{Promise.resolve(window.hwpBridge." + method + L"(" + argList + L")).then(function(s){"
			L"var o=null;try{o=JSON.parse(s);}catch(e){}"
			L"var out=s;if(P){try{out=String(P(o||{}));}catch(e){out='';}}"
			L"send(!(o&&o.ok===false),o&&o.error,out);"
			L"},function(e){send(false,String(e&&e.message||e),'');});"
			L"}catch(e){send(false,String(e&&e.message||e),'');}"
			L"})();";
		m_callDepth++;
		HRESULT hr = m_web->ExecuteScript(script.c_str(), nullptr);
		bool arrived = SUCCEEDED(hr) && Wait([this, id] { return m_results.count(id) > 0; });
		m_callDepth--;
		if (!m_events.empty() && m_callDepth == 0 && IsWindow()) PostMessage(WM_HWPX_EVENTS);
		if (!arrived) {
			m_results.erase(id);
			r.error = FAILED(hr) ? L"스크립트 실행 실패" + HrText(hr) : L"에디터 응답 시간 초과";
			Fail(r.error);
			return r;
		}
		r = m_results[id];
		m_results.erase(id);
		if (!r.ok) Fail(r.error);
		return r;
	}

	/** PB 의 UI 스레드를 막지 않도록 메시지를 돌리면서 기다린다 */
	template <class F>
	bool Wait(F done) {
		ULONGLONG until = GetTickCount64() + static_cast<ULONGLONG>(m_timeout > 0 ? m_timeout : 60) * 1000;
		while (!done()) {
			if (m_waitForever) {
				if (!m_web || !IsWindow()) return false;  // 기다리는 동안 컨트롤이 닫혔다
			} else if (GetTickCount64() > until) return false;
			MSG msg;
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
				if (msg.message == WM_QUIT) {
					PostQuitMessage(static_cast<int>(msg.wParam));
					return false;
				}
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
				if (done()) return true;
			}
			MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
		}
		return true;
	}

	bool NewPrintSettings(CComPtr<ICoreWebView2PrintSettings>& settings) {
		CComQIPtr<ICoreWebView2Environment6> env6(m_env);
		if (!env6 || FAILED(env6->CreatePrintSettings(&settings)) || !settings) return false;
		settings->put_Orientation(m_landscape ? COREWEBVIEW2_PRINT_ORIENTATION_LANDSCAPE : COREWEBVIEW2_PRINT_ORIENTATION_PORTRAIT);
		settings->put_MarginTop(0);
		settings->put_MarginBottom(0);
		settings->put_MarginLeft(0);
		settings->put_MarginRight(0);
		settings->put_ShouldPrintBackgrounds(TRUE);
		settings->put_ShouldPrintHeaderAndFooter(FALSE);
		return true;
	}
};

OBJECT_ENTRY_AUTO(__uuidof(HwpxEditorControl), CHwpxEditor)

// ---- DLL --------------------------------------------------------------------------

class CHwpxpbModule : public CAtlDllModuleT<CHwpxpbModule> {
public:
	DECLARE_LIBID(LIBID_HwpxpbLib)
};

CHwpxpbModule _AtlModule;

extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID reserved) {
	return _AtlModule.DllMain(reason, reserved);
}

// 재사용을 위해 붙들고 있는 화면·환경·임시 창이 있으면 DLL 을 내리지 않는다 (타이머가 DLL 코드를 부른다)
STDAPI DllCanUnloadNow() {
	Shared& s = S();
	if (s.env || s.parked || s.host || s.envCreating || s.live > 0) return S_FALSE;
	return _AtlModule.DllCanUnloadNow();
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) { return _AtlModule.DllGetClassObject(rclsid, riid, ppv); }

STDAPI DllRegisterServer() { return _AtlModule.DllRegisterServer(); }

STDAPI DllUnregisterServer() { return _AtlModule.DllUnregisterServer(); }
