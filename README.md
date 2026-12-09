# hwpxpb

HWPX(한글) 양식의 **누름틀·체크박스·라디오·드롭다운 값만** 넣고 빼는 도구입니다.
양식의 서식·표·배치는 건드리지 않습니다.

| 구성 | 위치 | 용도 |
|---|---|---|
| 엔진 (브라우저) | `engine/` | 값 대입/추출. 에디터 화면(PB·브라우저) 안에서 도는 JavaScript |
| Unix 서버 (Python) | `server/`, `Dockerfile` | 브라우저 없이 HTTP API·명령행으로 HWPX/PDF 생성, 에디터 화면 제공. 표준 라이브러리만 사용 → [서버 가이드](docs/server-guide.md) |
| 웹 에디터 | `pb/web/` (소스), `pb/dist/` (빌드 결과) | 서버 주소로 접속해 PC 의 HWPX 를 열고 편집·저장·인쇄 (PB 안에서도 같은 화면) |
| PB 연동 | `pb/` | PowerBuilder 12.1 창 안에 에디터를 넣는 WebView2 OCX (C++ 판은 .NET 불필요, .NET 4.8 판도 있음), 인쇄 포함, 서버 불필요 → [PB 가이드](docs/pb-guide.md) |

에디터 화면과 PDF 변환은 오픈소스 [rhwp](https://github.com/edwardkim/rhwp) (MIT, v0.8.7 고정)를 씁니다.

## 값 규칙

| 개체 | 이름 짓는 법 | 값 |
|---|---|---|
| 테이블 | [파일 > 문서 정보] 키워드나 설명에 `dbtable=테이블명` | |
| 누름틀 | 필드 이름 = 컬럼명 | 글자 |
| 누름틀 (여러 칸을 한 컬럼으로) | 이름 = `컬럼__아무거나` (예: `ADDR__1`, `ADDR__2`) | 문서 순서대로 `|` 로 이은 값 `서울시\|강남구`. 넣을 때는 나눠 차례로 넣고, 남는 조각은 마지막 칸에 그대로. 구분자는 바꿀 수 있음 (PB `GroupSep`, 서버 `groupSep`) |
| 체크박스 (하나) | 이름 = 컬럼명 | `Y` / `N` |
| 체크박스 (여러 개 중 선택) | 이름 = `컬럼__코드` (아래 [묶기](#체크박스-여러-개를-한-컬럼으로-묶기)) | 체크된 코드 `01,02` |
| 라디오 | 그룹 이름 = 컬럼명, 버튼 이름 = 값 | 선택된 버튼 이름 |
| 드롭다운 | 이름 = 컬럼명, 항목 = `코드:표시` | 코드. 넣을 때도 코드만 주면 됨. 구분자는 호출할 때 지정 (기본 `:`) |

추출 결과 예: `{"table":"TB_PRESCRIPTION","values":{"PT_NM":"홍길동","AGREE_YN":"Y","ITEM_CD":"01,02"}}`

### 체크박스 여러 개를 한 컬럼으로 묶기

체크박스 하나하나의 **이름**을 `컬럼__코드` 로 지으면, 앞부분(`__` 앞)이 같은 체크박스끼리 한 컬럼으로 묶입니다.
한글에서 체크박스를 고르고 [양식 개체 속성] 의 **이름** 칸에 적습니다. 양식 개체 속성의 "그룹 이름"은 쓰지 않습니다 (라디오 전용).

예: 검사 항목 `ITEM_CD` 에 체크박스 3개

| 체크박스 글자(캡션) | 이름 |
|---|---|
| 혈액 검사 | `ITEM_CD__01` |
| 소변 검사 | `ITEM_CD__02` |
| 영상 검사 | `ITEM_CD__03` |

- 추출: 체크된 것의 코드를 문서 순서대로 `,` 로 이음 → 혈액·영상에 체크했으면 `ITEM_CD = "01,03"`, 하나도 체크 안 했으면 `""`
- 대입: `ITEM_CD = "01,03"` 이면 `ITEM_CD__01`·`ITEM_CD__03` 은 체크, 나머지(`__02`)는 체크 해제. 목록에 없는 코드는 무시
- 코드에는 `,` 를 쓰지 않습니다. 컬럼명에는 `__` 를 쓰지 않습니다 (처음 나오는 `__` 에서 자름)
- 한 컬럼에 체크박스가 하나뿐이고 이름에 `__` 가 없으면 단독 체크박스 (`Y`/`N`) 입니다
- 하나만 고르게 하려면 체크박스 대신 라디오 (그룹 이름 = 컬럼, 버튼 이름 = 값) 를 씁니다

## XML 일괄 치환

값 규칙과 별개로 XML 원문의 글자를 한꺼번에 바꿉니다 (본문·머리말·문서정보 전체, 대소문자 구분, 누름틀 속성 `wstring:길이:` 표기도 고침).

```js
import { HwpxDocument, replaceText } from 'hwpx-form-engine';
const out = replaceText(bytes, { ptinfo: 'ptif' });                          // 함수 한 번
const out2 = new HwpxDocument(bytes).replaceText({ ptinfo: 'ptif' }).toBytes(); // 메서드 체인
```

```python
from hwpxpb import HwpxDocument, replace_text
out = replace_text(data, {"ptinfo": "ptif"})
```

## HWPX 를 일반 편집기로 고치기

HWPX 는 XML 파일들을 묶은 ZIP 입니다. 아래 도구로 폴더에 풀어서 VS Code 등으로 고친 뒤 다시 묶습니다 (Node 필요, `npm ci` 한 번).

```bash
node scripts/hwpx-xml.mjs unpack 양식.hwpx          # → 양식.hwpx.d/ (본문: Contents/section0.xml)
node scripts/hwpx-xml.mjs pack 양식.hwpx.d          # → 양식-edited.hwpx (원본은 그대로)
```

- 풀 때 XML 을 태그마다 줄 바꿔 들여 쓰고, 묶을 때 되돌립니다. 고치지 않고 다시 묶으면 원본과 같은 파일이 됩니다.
  글자 요소(`<hp:t>`, `xml:space="preserve"`) 안의 공백·줄바꿈은 글자이므로 건드리지 않습니다. `--raw` 를 주면 줄 맞춤 없이 원본 그대로 풉니다.
- 묶을 때 `mimetype` 을 맨 앞에 압축 없이 넣고, 나머지는 원래 순서를 따릅니다 (`.hwpx-xml.json` 에 기록, 지우지 마세요).
- 글을 바꿔도 줄 배치 정보(`<hp:linesegarray>`)는 다시 계산되지 않습니다. 한글이 열 때 다시 맞춥니다.
- 누름틀 안내문은 글자 수가 같이 적혀 있습니다 (`Direction:wstring:2:성명` 의 `2`). 안내문을 바꾸면 숫자도 맞춥니다.

## 개발

```bash
# Python 서버 (3.9 이상, 설치할 패키지 없음)
cd server && python3 -m unittest discover -s tests -t .

# 브라우저 엔진 + 두 엔진 결과 비교 (Node 가 있을 때)
npm ci && npm test
```

Python 엔진(`server/hwpxpb/engine.py`)과 브라우저 엔진(`engine/src/index.js`)은 같은 규칙으로 같은 결과를 냅니다.
한쪽을 고치면 다른 쪽도 고치고, `server/tests/test_parity.py` 로 결과가 같은지 확인합니다.

`pb/dist/` 는 `scripts/build-pb-web.sh` 로 만든 결과를 그대로 넣어 둔 것입니다. 에디터를 바꾸면 다시 빌드해서 함께 올립니다
(빌드에는 Rust·wasm-pack·Node 가 필요하지만, 서버 실행과 OCX 빌드에는 필요 없습니다).

## 라이선스
이 저장소는 MIT 라이선스입니다 ([LICENSE](LICENSE)). 함께 쓰는 rhwp 는 MIT (Copyright Edward Kim) 이며, 배포본에 그 고지를 포함합니다.
이 프로젝트는 한글과컴퓨터와 관련이 없습니다.
