# WindowFix 인수인계 (다른 PC·세션용)

- 갱신: 2026-12-23 (투명 작업표시줄, 최적화)
- 저장소: https://github.com/Mino7406/WindowFix — 브랜치 `main`
- 이 문서는 사무실 PC 등 **이 대화를 모르는 다른 세션**이 바로 이어서 작업할 수 있게 쓴 것이다.

## 0. 지금 이어서 할 일 (2026-12-23 저녁 기준, 끝나면 이 절을 지울 것)
브랜치 `feature/taskbar-transparency`에 투명 작업표시줄, 최적화, 창 멈춤 수정이 모두 합쳐져 있다. 테스트 304개 통과. **`main`에는 아직 아무것도 없다.**
설계는 `docs/superpowers/specs/2026-12-23-taskbar-transparency-design.md`(8절이 최신), DLL은 `native/README.md`.

사용자가 정한 순서:
1. **코드 리뷰에서 나온 것 고치기** (아래 "코드 리뷰 결과". 리뷰는 끝났고 고친 것은 아직 없다)
2. 고친 뒤 `<Version>`을 1.1.0으로 올리고 시험용 exe를 만든다: `dotnet publish src/WindowFix -c Release -r win-x64 -o publish`
3. **실제 작업표시줄 시험**: `docs/manual-test-checklist.md` 18~45번. 특히 상황 7가지, 모니터 2대, 탐색기 다시 시작, 관리자 권한, 메이플스토리. WindowFix를 끄고 켜는 것은 사용자에게 부탁한다(관리자 권한으로 돌 수 있음). 지금까지 실제로 확인한 것은 첫 DLL의 투명과 반투명 유리뿐이고, 버전 2 DLL과 상황별 모양은 확인 전이다.
4. 사용자가 시험 통과를 확인하면 `main`에 병합한다.
5. `main`을 push하고 릴리스 `v1.1.0`을 올린다. 파일 이름은 `WindowFix.exe` 그대로, pre-release 아님(README의 배포 방법). 노트에 넣을 것: 사용법, Windows 11 22H2 이상, 백신이 의심할 수 있음, "항상 관리자"일 때 창이 멈추던 문제 수정, 파일이 커진 이유(메모리 절약). 4번과 5번은 사용자가 미리 승인했지만 **3번을 사용자가 확인한 뒤에만** 한다.

### 코드 리뷰 결과 (`3d3534a` 기준, 치명적인 문제 없음)
A~C는 릴리스 전에 꼭 고친다. A~D와 F는 코드로 다시 확인했고, E는 리뷰어의 보고 그대로다. 각각 실패하는 테스트를 먼저 쓸 것.
- **A. 투명 작업표시줄만 켜도 부팅할 때마다 창 배치가 복원된다.** `AppHost.RunStartupAsync`가 `StartupPresetId ?? CurrentPresetId`로 배치를 고르는데, 이제 투명화만 켜도 자동 시작이 등록된다(`StartupRegistration.Sync`). 그래서 "시작 프로그램으로 설정"과 창 고정을 모두 꺼 둔 사람의 창이 부팅 때 움직이고 앱이 켜진다. → `LockEnabled || StartupPresetId is not null`일 때만 복원. 규칙을 Core에 두고 테스트.
- **B. 연결하는 도중 탐색기가 끝나면 기능이 바로 꺼진다.** DLL의 `Attach`가 `0x80070578`(ERROR_INVALID_WINDOW_HANDLE)을 주는데 `TaskbarController.ApplyJobAsync`는 `0x80070102`(시간 초과)만 다시 시도한다. 설계는 "60초 안에 3번"이다. → 이 코드도, 그리고 연결 오류 뒤 `FindTaskbar()`가 다른 창을 주는 경우도 시간 초과처럼 다시 시도. 탐색기가 반복해서 죽는 것은 `MayUse`가 막는다. `ExplorerDiesOnEveryAttach_StopsAfterThreeExplorers`의 가짜 엔진이 진짜 코드 값을 주게 바꾸고, `wf_taskbar.h`에는 주석만 추가(DLL을 다시 빌드할 필요 없음).
- **C. 창이 닫힌 채로 실패하면 이유를 알려 주지 않고 WindowFix가 끝난다.** `TaskbarFeature.OnResult`가 스위치를 끄고 저장한 뒤 `ExitIfIdle`로 종료되며, 이유는 메모리(`LastResult`)에만 있다. → 마지막 실패를 저장해 두고 다음에 열었을 때 카드에 보여 주고, 다시 켜면 지운다.
- D (작음). WindowFix가 켜진 뒤 TranslucentTB를 켜면 마지막 모양이 그 위에 남는다. → `OtherToolRunning`일 때도 `Restore()`.
- E (작음). 첫 연결 중에 껐다가 바로 켜면 창 상태가 바뀔 때까지 "바탕화면" 모양이 보일 수 있다. → `_readings`는 `ApplyAsync`가 아니라 감시를 실제로 멈추는 곳에서 비운다.
- F (작음). 나중 버전이 새 모양 이름을 저장하면, 이 버전으로 되돌렸을 때 설정 전체를 못 읽고 초기화한다(원본은 `.bak`). → 모르는 이름은 기본값으로 읽고, `TaskbarLooks`가 null이면 `Normalize`에서 채운다.
- 리뷰어가 읽지 않은 곳: `TaskbarLookEditor.xaml` 가운데, `taskbar-dll.yml`의 시험 작업, 테스트 파일 대부분. `TaskbarFeature`와 `AppHost`의 부팅 부분에는 테스트가 없다.

시험 때 함께 볼 것:
- 창 멈춤이 사라졌는지: "항상 관리자"로 켠 상태에서 다른 프로그램이 CPU를 많이 쓸 때 모양 버튼과 진하기 막대를 움직여 본다. 시작 기록(`%APPDATA%\WindowFix\startup.log`)에 `priority was low, raised to normal`이 있어야 한다.
- 메모리와 부팅 직후 시작 시간: 압축을 꺼서 메모리는 크게 줄지만 디스크에서 새로 읽는 첫 시작은 약 0.3초 늦다. 부팅 직후 값은 아직 재지 못했다.

사용자가 정한 것: 카드 이름은 "투명 작업표시줄 켜기", 옵션은 TranslucentTB와 같게(엿보기 버튼, 로그·설정 파일 메뉴, 프로그램별 규칙, 흐림 정도는 뺌), exe 압축은 끔. ReadyToRun은 효과가 0.03초뿐이라 넣지 않음. TranslucentTB는 GPL-3.0이므로 코드와 번역을 가져오지 않는다.

사무실 PC 상태: `publish/WindowFix.exe`는 첫 시험 버전(`3b0d61a`)이고 원래 v1.0.8은 `publish/backup-1.0.8/`에 있다. 그 PC의 탐색기에는 버전 1 DLL이 들어 있을 수 있어서, 거기서 시험하려면 새 exe로 바꾼 뒤 한 번 재부팅해야 한다. 첫 시험 버전을 실행한 적 없는 PC는 재부팅이 필요 없다.

## 1. 무엇을 만드는 중인가
듀얼 모니터에서 디스코드·카카오톡처럼 늘 켜 두는 창을 **원하는 자리에 고정**하는 Windows 앱.
- 배치(프리셋) 저장/적용, 창 고정(움직이면 되돌림), 재부팅 후 복원, 화면 가장자리 고정 탭, 트레이 아이콘.
- **핵심 원칙(사용자 요구): 처음 쓰는 사람도 설명 없이 쓸 수 있는 UI.** 쉬운 한국어, 툴팁, 다음에 할 일을 알려 주는 상태 문구.
- 설계 문서: `docs/superpowers/specs/2026-11-12-windowfix-design.md` (5.5~5.7이 최근 결정), 초기 구현 계획: `docs/superpowers/plans/2026-11-12-windowfix.md`, 수동 점검표: `docs/manual-test-checklist.md`.

## 2. 새 PC에서 시작하기
```bash
git clone https://github.com/Mino7406/WindowFix.git
```
- .NET 10 SDK 필요: `winget install Microsoft.DotNet.SDK.10` (설치 전 사용자에게 확인). PATH에 없으면 `C:\Program Files\dotnet\dotnet.exe`.
- 테스트: `dotnet test` (현재 304개 전부 통과. 통합 테스트는 실제 창을 잠깐 띄움)
- 실행(개발): `dotnet run --project src/WindowFix`
- 배포 exe: `dotnet publish src/WindowFix -c Release -r win-x64 -o publish` → `publish/WindowFix.exe` 하나(자체 포함, 약 157MB. 메모리를 96 → 39.5MB로 줄이려고 압축을 끔, 2026-12-23 사용자 결정. 다시 켤 때는 약 0.17초 빠르고, 디스크에서 새로 읽을 때는 약 0.28초 느림)
  - 화면 문구 목록: `docs/ui-text.md` (문구 189개, 파일:줄 링크. 문구를 바꾼 뒤에는 다시 뽑아 줄 것)
  - **WindowFix가 실행 중이면 exe가 잠겨서 publish 실패.** 고정이 켜져 있으면 창을 닫아도 백그라운드에 남는다(정상 동작). 사용자 허락을 받고 프로세스를 종료한 뒤 publish, 끝나면 다시 실행해 줄 것.

## 3. 구조
- `src/WindowFix.Core` — 테스트 가능한 로직 + Win32
  - `Model/` 설정 모델(`AppConfig`, `Preset`, `WindowEntry`, `AppSettings`: Theme, AlwaysAdmin 등)
  - `Storage/ConfigStore.cs` 설정 읽기/쓰기(원자적 저장, 손상 시 .bak, 읽기 실패 시 덮어쓰지 않음)
  - `Layout/` 좌표 변환(모니터 기준), 모니터 찾기, 고정 탭 위치·모양 계산
  - `Matching/WindowMatcher.cs` 창 매칭(저장 당시 제목 `SavedTitle` 우선, 카톡 채팅창 같은 닮은 창 `IsDecoy` 제외)
  - `Apply/` 배치 저장(`PresetCapture`)·적용(`PresetApplier`, 결과 `ApplyOutcome`: NeedsAdmin, LaunchFailed 등)
  - `Lock/` 고정 판단(`LockTracker`), 되돌리기 제한(`SnapBackPolicy`, 사람이 직접 끈 건 항상 되돌림), 일시정지(`LockController`), WinEvent 훅(`WinEventLockService`)
  - `Startup/` 부팅 복원 시퀀스, 시작 등록(Run 키 / "항상 관리자"면 작업 스케줄러), 단일 실행, 종료 규칙(`AppLifetime`)
  - `Taskbar/` 투명 작업표시줄. `TaskbarController`(백그라운드 작업자 하나, 마지막 요청만 처리), `WindowsTaskbarSensor`(창 이벤트로 7가지 상황을 모니터별로 알아냄, 타이머 없음), `NativeTaskbarLibrary`(DLL을 `%LOCALAPPDATA%\WindowFix\native\<해시>`에 풀고 해시 확인), `Native/WindowFixTaskbar.dll`
- `native/` — 탐색기 안에서 작업표시줄을 그리는 C++ DLL. **이 PC에서는 빌드하지 않는다**: 이름에 `taskbar`가 든 브랜치를 push하면 GitHub Actions가 빌드하고 시험하며, 통과한 실행의 산출물을 `BUILD.txt`와 함께 `Taskbar/Native/`에 넣는다(`native/README.md`). 헤더의 계약 버전을 올리면 `NativeTaskbarEngine.ApiVersion`도 같이 올릴 것(테스트가 확인함). 탐색기는 한 번 읽은 DLL을 다시 시작할 때까지 놓지 않으므로, 계약 버전이 바뀐 업데이트 뒤에는 재부팅 안내가 나온다.
- `src/WindowFix` — WPF 화면
  - `MainWindow` 사이드바(배치 목록·우클릭 메뉴·설정) + 배치 화면(창 고정 카드, 미리보기, 이 배치의 창, 창 설정 패널) + 설정 탭
  - `SaveDialog` 새 배치 만들기 / 배치 수정(누른 모니터 크게, 나머지는 썸네일)
  - `Controls/MonitorPreview.cs` 모니터 미리보기(리테인드 모드, hover 들어올림 애니메이션)
  - `FloatingLockButton` 가장자리 고정 탭(8px 막대 + 흰 테두리 → hover 시 펼침, 일시정지면 주황으로 펼친 채, 처음 뜰 때 2.5초 펼쳐 위치 알림). 끌어 놓으면 vsync 맞춘 별도 스레드(DwmFlush)로 0.36초 미끄러진 뒤 0.17초 접힘(겹치지 않게 순서대로), 위치 저장은 접힘 뒤
  - `Dialogs/AppDialog` Windows 기본 MessageBox/InputBox 대체
  - `TaskbarFeature.cs` + `Controls/TaskbarCard`·`TaskbarLookRow`·`TaskbarLookEditor`·`ColorPicker` 투명 작업표시줄 카드(상황별 모양, 펼친 동안 미리 보기)
  - `Themes/Dark.xaml`, `Light.xaml` + `ThemeManager.cs`(시스템/라이트/다크, 시스템 따라가기)
  - `Tray/` 트레이 아이콘 + 테마 메뉴 렌더러
- `tests/WindowFix.Core.Tests` — xUnit

## 4. 사용자 관련해서 꼭 지킬 것
- 사용자 설정 파일 `%APPDATA%\WindowFix\config.json`(실제 배치가 들어 있음)은 **절대 덮어쓰거나 지우지 말 것.** 테스트는 별도 경로/가짜로.
- 업데이트해도 기존 사용자의 배치가 유지돼야 함 → 설정 모델에 필드를 추가할 땐 기본값을 안전하게, `Load_ConfigFromFirstRelease_KeepsLayoutsAndFillsNewSettings` 테스트 유지.
- **GitHub push는 사용자가 요청할 때만.** 커밋 메시지 끝에 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- **릴리스(GitHub Releases)는 보류.** 사용자가 지시할 때까지 만들지 말 것.
- **자동 업데이트 기능은 사용자가 "1.0 완성"을 선언한 뒤에** 만든다(GitHub Releases 기반, 설계 메모는 6절).
- 사용자 PC에서 마우스를 움직이는 자동 클릭 테스트는 사용자가 거부한 적 있음 → 하지 말고, 화면 캡처/UI Automation 읽기 위주로.
- 응답은 한국어, 쉬운 말.

## 5. 현재 상태
- 동작 확인됨(실제 앱): 메인 화면, 설정 탭, 배치 수정 창(모니터 클릭), 모니터 hover, 저장 대화상자, 고정/되돌림(별도 테스트 창으로), 작업 스케줄러 등록 명령.
- **아직 사람이 직접 확인 안 된 것**: 우클릭 메뉴·트레이 메뉴의 새 모양, 삭제 확인 창, "항상 관리자 권한" 켜기(UAC 흐름), 메이플 등 관리자 권한 게임 고정, 새 고정 탭 펼침 동작, 다크 테마 전체, 재부팅 복원, 친구 PC(.NET 없는 PC) 실행. → `docs/manual-test-checklist.md`
- 2026-11-13 사무실 PC에서 고친 것(사용자 확인함): 가장자리 탭 끌 때 에러창 무한반복(NaN 크기 애니메이션), 탭이 바탕에 묻힘, 놓을 때 애니메이션(스르륵 → 접힘, 멈칫·튐 없음), 모니터 hover 가려짐, 새 배치/배치 수정 창 [↻ 새로고침]+돌아오면 자동 다시 읽기, 이름 바꾸기·삭제·맞추기 버튼 묶음(고정 중인 배치면 맞추기 숨김, 고정 중 다른 배치면 "이 배치로 바꾸기"), 설정 → "↩ 돌아가기", 상태 문구 상자, 미리보기 창 우클릭 기능 제거, 트레이 "끝내기" 색, 트레이 "WindowFix 설정", 사이드바 로고 벡터화(흐림).
- 성능 점검(사용자 요구: 보조 도구라 성능 저하 금지): 가만히 있을 때 CPU 0%, 창 끌 때만 잠깐 1~4%(4코어 전체 기준), 메모리 55~75MB. 고친 것: LOCATIONCHANGE 훅을 고정 중인 창의 프로세스에만(마우스 커서 이벤트까지 받던 것), 설정 저장마다 schtasks.exe 2번 동기 실행하던 것 → 관련 값이 바뀔 때만 백그라운드로, 탭 그림자 효과 제거.
- 사용자 PC 특이사항: 모든 프로그램이 관리자 권한으로 도는 환경으로 보임(UAC 꺼짐 추정). 관리자 관련 판단은 "WindowFix보다 권한이 높은 창"일 때만 걸리게 해 둠.

## 6. 남은 일 / 후보
1. 마지막에 넣은 트레이 "WindowFix 설정" 메뉴와 벡터 로고는 실제 앱에서 사용자 확인 전.
2. 미뤄 둔 작은 문제(최종 리뷰에서 나온 것):
   - 응답 없는 창도 "맞췄어요"로 표시될 수 있음(비동기 SetWindowPos)
   - 최대화로 저장한 창을 다른 모니터로 보내면(Win+Shift+→) 되돌리지 않음
   - 모니터 배율 변경/모니터 분리 시 고정 탭이 가장자리에서 어긋날 수 있음
   - 부팅 직후 같은 프로그램 창 두 개가 잠깐 한 자리를 두고 겹칠 수 있음(5초 뒤 재적용으로 바로잡힘)
3. 1.0 선언 후: 자동 업데이트 — 시작 시/하루 1회 `releases/latest` 확인, 배너+트레이 알림, 내려받아 exe 교체 후 재실행, 설정 탭 "업데이트 자동 확인" 토글, README에 릴리스 절차.

## 7. 작업하면서 밟은 함정
- WPF `Window` 안에서 `ThemeMode`는 `Window.ThemeMode` 속성과 충돌 → `Core.Model.ThemeMode.X`로 쓸 것.
- XAML 주석에 `--` 넣으면 빌드 오류.
- `ContextMenu`를 `Style` Setter 안에 직접 넣고 `Click` 핸들러를 달면 실행 시 XAML 로드가 터짐(InvalidCastException) → 리소스로 분리(`LayoutMenu`).
- RadioButton 네비게이션은 `Click` 말고 `Checked`로(키보드/UIA 선택도 반응하게).
- 미리보기를 매 프레임 `InvalidateVisual`로 다시 그리면 끊김 → 자식 비주얼 + 변환 애니메이션으로.
- 작업 스케줄러는 기본 우선순위 7로 실행해서 CPU는 BelowNormal, 디스크와 메모리도 낮음이 된다("항상 관리자"가 이 경우). CPU가 바쁠 때 WindowFix 창만 5~10초 멈췄고, WindowFix가 켠 프로그램도 낮은 우선순위를 물려받았다 → 시작하자마자 `ProcessPriority.RaiseToNormal()`. 직접 실행하면 재현되지 않으니 멈춤을 볼 때는 예약 작업으로 켜서 볼 것.
- PowerShell에서 Win32 함수에 `$null` 문자열을 넘기면 빈 문자열로 바뀜.
- Git Bash heredoc 안에 따옴표가 많은 Python을 넣으면 깨지기 쉬움 → 스크립트를 파일로 저장해서 실행.
- **Claude 데스크톱 앱 안에서 WindowFix를 Start-Process로 켜면 %APPDATA%가 `...\Packages\Claude_...\LocalCache\Roaming`으로 바꿔치기돼서 빈 설정으로 뜸**(사용자가 설정이 날아간 줄 앎). `explorer.exe "<전체경로>\WindowFix.exe"`로 켤 것. Claude 쪽 도구로 config.json을 읽어도 그 가짜 사본이 보일 수 있음.
- "항상 관리자"가 켜진 PC에서는 WindowFix가 관리자 권한이라 Claude가 Stop-Process로 못 끔 → 사용자에게 트레이에서 종료를 부탁하고, 그동안은 `dotnet build -o <임시폴더>`로 컴파일만 확인.
- `Width`/`Height`가 Auto(NaN)인 요소에 From 없는 DoubleAnimation을 걸면 매 프레임 예외 → 시작값을 꼭 줄 것. 투명 창(AllowsTransparency)에 Effect를 걸면 CPU로 그려져 애니메이션이 끊김.
