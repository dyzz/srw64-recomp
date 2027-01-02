---
title: 자주 묻는 질문
lead: 첫 실행, 저장 데이터 이전, HD 팩 업데이트와 오류 해결 방법을 안내합니다.
---

<span id="install"></span>

## 설치와 실행

<span id="rom"></span>

### 어떤 ROM이 필요한가요?

《슈퍼로봇대전 64》 **일본판 Rev 0** ROM(`.z64`, `.v64`, `.n64`)을 직접 준비하세요. 원작 데이터는 ROM에서 읽으며 다운로드 파일에는 ROM이 포함되지 않습니다. [SHA-256 확인](/ko/install/#rom)

<span id="rom-location"></span>

### ROM은 어디에 넣나요?

먼저 압축을 푸세요. 이름을 바꿀 때는 확장자를 유지해 `rom.z64`, `rom.v64`, `rom.n64` 중 하나로 지정하세요.

- **Windows** — `Marchwind64.exe`와 같은 폴더나 `%LOCALAPPDATA%\SRW64Recomp\`에 넣으세요. 확장자를 표시해 `rom.z64.z64`가 되지 않도록 하세요.
- **Linux / Steam Deck** — `marchwind64.sh`와 같은 폴더 또는 `~/.local/share/srw64-recomp/`.
- **macOS / Android** — 첫 실행 시 파일을 선택하세요. 이름은 그대로 두세요.
- **Switch** — SD 카드의 `/switch/Marchwind64/`.

### 에뮬레이터가 필요한가요? 원작과 어떻게 다른가요?

에뮬레이터나 BIOS 없이 실행됩니다. 원작 스토리를 유지하면서 와이드 화면, 빨리 감기, 대화 기록, 자동 저장을 추가했습니다. 규칙 수정은 ‘설정 → 게임 규칙’에서 끌 수 있습니다. [시스템 요구 사항](/ko/install/#requirements) · [Android 호환 기기](/ko/android/)

### Windows에서 포터블 모드를 쓰려면?

`Marchwind64.exe` 옆에 빈 `user-data` 폴더를 만드세요. 처음 실행하면 기존 저장 데이터와 설정을 가져오고 정상 종료하면 원래 위치에도 동기화합니다. 다른 PC로 옮길 때는 게임 폴더 전체를 복사하세요.

### Switch에서 실행과 업데이트는 어떻게 하나요?

**R**을 누른 채 아무 게임이나 실행한 뒤 hbmenu에서 Marchwind64를 선택하세요. 앨범 모드는 메모리가 부족합니다. 첫 가져오기는 약 30초 걸리며 플레이 중 가끔 끊길 수 있습니다.

Switch는 업데이트 알림이 없습니다. [새 버전](/ko/install/#switch)을 풀기 전에 기존 `fonts`, `dialogue`, `stages`, `splash` **네 폴더만** 삭제하세요. `game`, 저장 데이터와 설정은 유지하세요.

<span id="saves"></span>

## 저장 데이터

### 저장 데이터를 백업하거나 옮기려면?

**게임을 종료하고 `saves` 폴더 전체를** 새 기기의 해당 위치에 복사하세요.

- **Windows** — `%LOCALAPPDATA%\SRW64Recomp\saves`
- **Windows 포터블 모드** — `user-data\saves`
- **macOS** — `~/Library/Application Support/SRW64Recomp/saves`
- **Linux / Steam Deck** — `~/.local/share/srw64-recomp/saves`
- **Android** — 파일 → Marchwind64 → `saves`
- **Switch** — `/switch/Marchwind64/saves`

### 에뮬레이터와 저장 파일을 주고받을 수 있나요?

‘설정 → 저장’에서 슬롯 1, 2를 ares, Project64, mupen64plus, RetroArch용으로 내보낼 수 있습니다. 가져올 파일을 `import`에 넣고 같은 메뉴에서 불러오세요. 기존 슬롯은 유지됩니다. `cartridge.sram`과 ares의 `.ram` 파일은 서로 바로 복사할 수 있습니다.

### 즉시 저장이 되나요?

지원하지 않습니다. 맵 클리어 후, 출격 전, 매 턴 시작 시 자동 저장합니다. 타이틀 화면에서 턴 저장을 불러오면 해당 턴 처음부터 시작합니다. ‘설정 → 저장’에서 보관 개수(기본 인터미션 3개, 턴 5개)를 바꾸거나 자동 저장을 끌 수 있습니다.

<span id="hd"></span>

## HD 팩

### 어떻게 설치하나요?

선택 사항인 [HD 팩](/ko/install/#hd)은 그래픽만 바꿉니다. AI로 다시 그리거나 확대한 이미지의 출처는 동봉된 설명을 참고하세요.

- **PC** — `hd`를 사용자 데이터 폴더나 게임 실행 파일 옆에 두세요. 사용자 폴더가 우선입니다. macOS에서는 먼저 Finder에서 앱을 응용 프로그램 폴더로 옮기세요.
- **Android** — 앱 아이콘을 길게 눌러 ‘HD 팩 가져오기’를 선택하고 ZIP 파일을 여세요.
- **Switch** — Switch 전용 팩을 SD 카드 최상위 폴더에 푸세요.

<span id="hd-update"></span>

### 업데이트할 때 덮어써도 되나요?

**폴더를 덮어쓰거나 병합하지 마세요.** HD 팩 버전이 그대로면 다시 받을 필요가 없습니다. PC에서 직접 업데이트하거나 다시 설치하려면 다음 순서를 따르세요.

1. 게임을 종료하고 `hd`의 이름을 `hd-old`로 바꾸세요.
2. 새 팩의 압축을 풀고 새 `hd` 폴더를 원래 위치에 두세요.
3. 전투가 정상적으로 시작되면 `hd-old`를 삭제하세요. 저장 데이터에는 영향이 없습니다.

### 원본과 HD를 전환하려면?

**4**, **F6**, 오른쪽 스틱 누르기 또는 ‘설정 → 일반 → 이미지’로 전환하세요. HD 팩을 설치하면 시작할 때마다 HD가 적용됩니다. 맵 유닛 아이콘은 별도로 원본을 선택할 수 있고 설정이 유지됩니다.

## 언어와 조작

### 언어나 키 설정을 바꾸려면?

‘설정 → 언어’에서 중국어, 영어, 일본어, 한국어(번역: [테오](https://github.com/jung5441))를 선택하면 다음 실행 시에도 유지됩니다. ‘설정 → 조작’에서 단축키를 확인하고 키와 버튼을 바꿀 수 있습니다. Android에서 컨트롤러가 없을 때는 화면을 터치하면 버튼이 나타납니다.

### Steam Deck에서 종료하려면?

Steam 메뉴에서 ‘게임 종료’를 선택하면 저장 후 종료됩니다.

## 문제 해결

### HD에서 전투 시작 시 게임이 종료되나요?

원본 그래픽으로 전환한 뒤(키보드 **F6**) 같은 전투를 시도하세요. 정상적으로 시작되면 이전 파일이 남아 있을 수 있으니 [HD 팩을 다시 설치](#hd-update)하세요. 계속 종료되면 [문제 보고서를 보내 주세요](#report).

<span id="gpu"></span>

### 구형 GPU도 되나요? 화면이 멈추면 어떻게 하나요?

Windows에서는 구형 GPU에 Direct3D 11 호환 모드를 자동으로 시도합니다. 이 모드에서는 프레임 보간, MSAA, RetroArch 필터를 사용할 수 없습니다.

- **Windows** — GPU 제조사 사이트에서 최신 드라이버를 받으세요. GPU가 두 개라면 둘 다 업데이트하세요.
- **Linux** — 배포판의 Mesa 또는 NVIDIA 드라이버를 업데이트하세요. **Steam Deck**에서는 SteamOS를 업데이트하세요.

<span id="report"></span>

### 오류 신고나 번역 제안은 어디에서 하나요?

**오류** — ‘설정 → 피드백’에서 문제 보고서를 내보내 [GitHub Issues](https://github.com/dyzz/srw64-recomp/issues)에 버전, 플랫폼, 재현 방법과 함께 첨부하세요. 설정과 최근 로그가 포함되며 ROM과 저장 데이터는 제외됩니다.

**번역** — [스토리](/ko/story/) 또는 [도감](/ko/library/)에서 해당 문장 옆에 제안을 남겨 주세요.
