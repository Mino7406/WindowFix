# 작업표시줄 투명화 Implementation Plan

> **For agentic workers:** 담당 세션마다 자기 작업(Task) 하나만 한다. REQUIRED SUB-SKILL: superpowers:executing-plans 로 자기 Task를 단계별로 실행한다.

**Goal:** WindowFix 설정에서 켜고 끄는 윈도우 11 작업표시줄 투명화.

**Architecture:** 탐색기 안에서 작업표시줄 배경 채우기를 바꾸는 C++ DLL, 그 DLL을 안전하게 다루는 Core 컨트롤러, 설정 카드와 앱 수명 연결의 세 조각. 조각 사이 규격은 기준 커밋에 이미 들어 있다.

**Tech Stack:** C++20 + C++/WinRT + `xamlOM.h`(GitHub Actions `windows-latest`), .NET 10, WPF, xUnit.

**Spec:** `docs/superpowers/specs/2026-12-23-taskbar-transparency-design.md`

## Global Constraints

- TranslucentTB(GPL-3.0)의 코드를 복사하거나 옮겨 적지 않는다.
- 윈도우 11 빌드 22621 이상 x64만 지원한다.
- 주기적으로 도는 타이머를 두지 않는다. 가만히 있을 때 CPU 0%.
- `%APPDATA%\WindowFix\config.json`을 절대 건드리지 않는다. 테스트는 임시 폴더로 한다.
- 실행 중인 WindowFix, 탐색기, TranslucentTB를 끄거나 재시작하지 않는다. 실제 탐색기에 DLL을 넣지 않는다(지휘 세션이 사용자 허락을 받아 진행).
- 마우스·키보드를 움직이는 자동 테스트를 하지 않는다.
- 화면 문구는 쉬운 한국어 해요체. 코드 주석은 기존처럼 영어.
- 규격 파일 `native/TaskbarTap/include/wf_taskbar.h`, `src/WindowFix.Core/Taskbar/TaskbarContracts.cs`의 형식은 지휘 세션만 바꾼다. 바꿀 필요가 있으면 지휘 세션에 요청한다. (예외: Task 2는 `TaskbarControllers.CreateDefault()` 본문과 `UnavailableTaskbarController`를 바꾼다.)
- 질문은 사용자에게 하지 않고 지휘 세션에 보낸다.
- `main`에는 커밋·push하지 않는다. PR·릴리스를 만들지 않는다. push는 Task 1만 자기 브랜치에 한다.

## 담당과 파일

| 담당 | 브랜치(앱이 접두어·접미어를 붙임) | 만지는 파일 |
|---|---|---|
| Task 1 DLL | `taskbar-dll` | `native/**`(규격 헤더 제외), `.github/workflows/taskbar-dll.yml`, `src/WindowFix.Core/Taskbar/Native/WindowFixTaskbar.dll`, 같은 폴더 `BUILD.txt` |
| Task 2 로직 | `taskbar-core` | `src/WindowFix.Core/Taskbar/**`(위 `Native/` 제외), `src/WindowFix.Core/Startup/StartupRegistration.cs`, `src/WindowFix.Core/WindowFix.Core.csproj`, 관련 테스트 |
| Task 3 화면 | `taskbar-ui` | `src/WindowFix/**`, `docs/ui-text.md`, `docs/manual-test-checklist.md` |
| 통합 | `feature/taskbar-transparency` | 지휘 세션: 병합, 실제 시험, 최종 검토 |

## Review Focus

1. 탐색기가 반복해서 재시작됨 → 다시 넣기를 멈추고 스위치를 끈다. (Task 2 `Created_ThreeTimesInAMinute_GivesUp`)
2. 슬라이더를 빠르게 끔 → 밀리지 않고 마지막 값이 적용된다. (Task 2 `Apply_WhileBusy_KeepsOnlyLatest`)
3. 꺼낸 DLL 파일이 바뀌었거나 잘림 → 불러오지 않고 다시 꺼낸다. (Task 2 `Extract_TamperedFile_IsReplaced`)
4. 관리자 권한으로 다시 시작해 이전 프로세스가 늦게 끝남 → 새 프로세스의 투명화가 풀리지 않는다. (Task 1 호스트 교체 테스트)
5. 적용이 끝나기 전에 스위치를 끔 → 최종 상태는 원래 모습이다. (Task 2 `Restore_AfterPendingApply_Wins`)

---

### Task 1: 탐색기 DLL

**Interfaces:**
- Consumes: `native/TaskbarTap/include/wf_taskbar.h`
- Produces: x64 `WindowFixTaskbar.dll`. 헤더의 함수 4개를 이름 그대로(꾸밈 없이) 내보낸다.

- [ ] **Step 1: 빌드 틀.** `native/TaskbarTap/`에 CMake 프로젝트를 만든다. C++20, `/W4 /WX`, 정적 런타임(`/MT`), x64 Release. C++/WinRT 헤더는 Windows SDK 것을 쓴다. 외부 패키지는 쓰지 않는다.
- [ ] **Step 2: Actions.** `.github/workflows/taskbar-dll.yml`: `push`(브랜치 `**taskbar**`, 경로 `native/**`와 이 파일)와 `workflow_dispatch`. `permissions: contents: read`. 빌드 → 테스트 → `dumpbin /exports`로 함수 4개 확인 → DLL과 SHA-256을 artifact `WindowFixTaskbar`로 올린다.
- [ ] **Step 3: 테스트부터.** 탐색기 없이 시험할 수 있는 부분을 분리해 `native/TaskbarTap/tests/`에 콘솔 테스트를 만든다.
  - `sizeof(WfTaskbarAppearance) == 16`, `WfTaskbar_GetVersion` → `S_OK`, 값 1
  - `WfTaskbar_Attach(nullptr, …)` → `E_INVALIDARG`; `WfTaskbar_Apply(nullptr)`과 `size`가 16이 아닌 값 → `E_INVALIDARG`; 연결 전 `Apply`/`Restore` → `HRESULT_FROM_WIN32(ERROR_NOT_READY)`
  - 호스트 감시: A를 연결한 뒤 B를 연결하고 A를 종료 → 되돌리기 호출 0번. 이어서 B를 종료 → 1번
- [ ] **Step 4: 탐색기 쪽 구현.** XAML Diagnostics로 `Taskbar.TaskbarFrame` 아래 `BackgroundFill`·`BackgroundStroke` 도형을 찾아 `Fill`을 바꾼다. 원래 채우기를 저장해 두고 되돌린다. Clear는 `SolidColorBrush`, Glass는 `AcrylicBrush`(`TintColor`는 RGB, `TintOpacity`는 알파/255, `FallbackColor`는 `tintArgb`). 나중에 생기는 작업표시줄에는 마지막 모양을 적용한다. Windows가 테마 변경 등으로 채우기를 바꾸면 그 값을 새 원래 값으로 기억하고 우리 모양을 다시 적용한다. 모든 진입점에서 예외를 막아 탐색기로 새어 나가지 않게 한다.
- [ ] **Step 5: 프로세스 간 통신.** 통신 객체는 탐색기 쪽(일반 권한)이 만들어 관리자 권한 WindowFix도 열 수 있게 한다. 호스트 종료 감시는 WindowFix가 관리자 권한일 때도 동작해야 한다(예: 호스트가 자기 프로세스 핸들을 `DuplicateHandle`로 탐색기에 넘김). 탐색기 UI 스레드를 기다리게 하지 않는다.
- [ ] **Step 6:** 브랜치를 push하고 Actions가 통과할 때까지 고친다. 통과한 DLL을 내려받아 `src/WindowFix.Core/Taskbar/Native/WindowFixTaskbar.dll`에 넣고, `BUILD.txt`에 소스 커밋, Actions 실행 주소, SHA-256을 적어 커밋한다.

### Task 2: Core 컨트롤러

**Interfaces:**
- Consumes: `TaskbarContracts.cs`, `wf_taskbar.h`의 함수 4개(P/Invoke, `StdCall`)
- Produces: `TaskbarControllers.CreateDefault()`가 진짜 컨트롤러를 돌려준다. `TaskbarTheme.IsLight() : bool`(레지스트리 `SystemUsesLightTheme`, 값이 없으면 `true`), `TaskbarTheme.TransparencyEnabled() : bool`(`EnableTransparency`, 값이 없으면 `true`).

- [ ] **Step 1: 테스트부터.** 가짜 `ITaskbarEngine`과 기존 `FakeClock`으로 `TaskbarControllerTests.cs`:
  - `Apply_AttachesOnceThenApplies`: 두 번 적용 → `Attach` 1번, `Apply` 2번, 결과 `Applied`
  - `Apply_WhileBusy_KeepsOnlyLatest`: 첫 적용이 막힌 동안 5번 호출 → 엔진 `Apply`는 총 2번, 마지막 값
  - `Restore_AfterPendingApply_Wins`: 적용 대기 중 `RestoreAsync` → 마지막 엔진 호출이 `Restore`
  - `Apply_OnOldWindows_IsUnsupported`, `Apply_WithTranslucentTb_ChangesNothing`(`OtherToolRunning`, `Attach` 0번)
  - `Attach_VersionMismatch_AsksForRestart`: `0x80070666` → `RestartNeeded`
  - `Attach_TimesOut_RetriesThreeTimes`: `0x80070102` 계속 → `Attach` 3번(사이 10초) 뒤 `Failed`
  - `Created_ReappliesLastAppearance`: `OnTaskbarCreated` → `Attach` 다시, 마지막 값 적용. 복원된 상태였다면 아무것도 하지 않음
  - `Created_ThreeTimesInAMinute_GivesUp`: 60초 안 3번째에 `Failed`, 더는 `Attach` 없음. 사용자가 다시 `ApplyAsync`를 부르면 새로 시작
- [ ] **Step 2: `TaskbarController`** 구현(생성자: `ITaskbarEngine`, 기존 `IClock`, 지연 함수 `Func<TimeSpan, Task>`). 엔진 호출은 모두 백그라운드에서 하나씩 한다.
- [ ] **Step 3: DLL 꺼내기.** `NativeTaskbarLibrary.EnsureExtracted(Stream dll, string baseDir) : string`. 경로는 `<baseDir>\<SHA-256 앞 16자, 소문자>\WindowFixTaskbar.dll`. 테스트: `Extract_WritesFile`, `Extract_Again_ReusesFile`, `Extract_TamperedFile_IsReplaced`. 탐색기가 잡고 있어 바꿀 수 없으면 불러오지 않고 예외를 던진다(컨트롤러는 `Failed`).
- [ ] **Step 4: `NativeTaskbarEngine`** 구현. csproj에는 `Taskbar\Native\WindowFixTaskbar.dll`이 **있을 때만** `EmbeddedResource`(`LogicalName="WindowFixTaskbar.dll"`)로 넣는다. 없으면 `Attach`가 `E_FAIL`에 해당하는 값을 돌려준다. `IsOtherToolRunning`은 프로세스 이름 `TranslucentTB`로 판단한다.
- [ ] **Step 5: `StartupRegistration.Sync`**의 `boot` 조건에 `s.TaskbarEnabled`를 더한다. 테스트: 투명화만 켜져 있어도 Run 키가 등록되고, 끄면 지워진다.
- [ ] **Step 6:** `dotnet test` 전체 통과, 커밋.

### Task 3: 설정 화면과 앱 연결

**Interfaces:**
- Consumes: `TaskbarControllers.CreateDefault()`, `ITaskbarController`, `TaskbarAppearance.From`, `AppSettings.Taskbar*`. Task 2의 `TaskbarTheme`는 아직 없으므로 `src/WindowFix/TaskbarFeature.cs` 안에 같은 뜻의 private 함수를 두고 `// TODO(integration): TaskbarTheme`로 표시한다. 통합 때 지휘 세션이 바꾼다.
- Produces: 사용자가 쓰는 화면.

- [ ] **Step 1: 설정 카드.** `MainWindow.xaml` 설정 탭의 "창 고정 위젯 사용" 카드 다음에 기존 카드·스위치·`Segment` 모양 그대로 넣는다. 문구:
  - 제목 `작업표시줄 투명하게`, 설명 `작업표시줄 배경을 지워서 바탕화면이 비쳐 보이게 해요. 아이콘과 시계는 그대로예요.` 줄바꿈 뒤 `켜 두면 창을 닫아도 WindowFix가 백그라운드에서 계속 실행돼요.`
  - `모양`: `투명` / `반투명 유리`, `진하기`: 0~100 슬라이더와 `0%` 표시, 체크 `위쪽 얇은 선 숨기기`. 스위치가 꺼져 있으면 이 줄들을 숨긴다.
  - 상태 문구(`Hint`): `OtherToolRunning` → `TranslucentTB가 켜져 있어요. TranslucentTB를 끈 뒤 이 스위치를 다시 켜 주세요.` / `RestartNeeded` → `컴퓨터를 다시 시작하면 적용돼요.` / `Failed` → `작업표시줄을 바꾸지 못해서 껐어요. 다시 켜 보고, 계속 안 되면 컴퓨터를 다시 시작해 주세요.` / `Unsupported` → 스위치를 못 누르게 하고 `윈도우 11 22H2 이상에서 쓸 수 있어요.` / 유리 + 투명 효과 꺼짐 → `Windows 투명 효과가 꺼져 있어서 단색으로 보여요. Windows 설정 > 개인 설정 > 색에서 켤 수 있어요.`
- [ ] **Step 2: 슬라이더.** 끄는 동안에는 `ApplyAsync`만 부르고, 설정 저장은 손을 뗐을 때 한 번 한다(키보드로 바꾸면 바꿀 때마다 저장). 슬라이더 모양은 라이트·다크 테마 모두 `App.xaml`의 기존 색 리소스를 쓴다.
- [ ] **Step 3: `TaskbarFeature`.** 컨트롤러를 갖고 있는 클래스를 새로 만들어 `AppHost`가 하나 소유한다. `FinishStartup`에서 켜져 있으면 적용한다(부팅 때는 `ShellReady` 뒤라 그대로 안전). 숨은 최상위 창으로 `TaskbarCreated`를 받아 `OnTaskbarCreated()`를 부른다(메시지 전용 창은 방송을 못 받는다). 관리자 권한일 때도 받도록 `ChangeWindowMessageFilterEx`로 허용한다. Windows 테마가 바뀌면 색을 다시 적용한다. `Failed`면 `TaskbarEnabled = false`로 저장한다.
- [ ] **Step 4: 종료.** `Shutdown`과 관리자 권한 재시작 때 `RestoreAsync`를 최대 2초 기다린다. `SyncRunKey`의 비교 값과 snapshot에 `TaskbarEnabled`를 넣는다. `AppLifetime` 호출은 기준 커밋에 이미 반영돼 있다.
- [ ] **Step 5:** `dotnet build src/WindowFix -o <임시폴더>`로 확인한다(실행 중인 exe가 잠겨 있을 수 있음). `docs/ui-text.md`에 새 문구를, `docs/manual-test-checklist.md`에 켜기·끄기·모니터 2대·재부팅·탐색기 재시작·강제 종료·관리자 권한·TranslucentTB 동시 실행 항목을 더한다. 커밋.

### Task 4: 통합 (지휘 세션)

- [ ] 세 브랜치의 변경을 직접 검토하고, 사용자 확인을 받아 `feature/taskbar-transparency`에 합친다.
- [ ] `TODO(integration)`을 정리하고 `dotnet test`와 앱 빌드를 통과시킨다.
- [ ] 사용자 허락을 받아 실제 탐색기에서 점검표를 확인한다. 특히 관리자 권한 실행과 메이플스토리 동시 실행.
- [ ] 전체 브랜치 코드 검토 후 결과를 보고한다. main 병합과 릴리스는 사용자가 지시할 때만 한다.

---

## 개정 1: TranslucentTB와 같은 옵션 (설계 8절)

각 담당은 먼저 자기 브랜치에 `refs/heads/feature/taskbar-transparency`를 병합하고 시작한다. Global Constraints와 만지는 파일은 그대로다.

### Task 5: DLL (DLL 담당)
- [ ] `WfTaskbar_ApplyTo`를 내보낸다. 규칙은 헤더 주석대로: 다음 `Apply`가 개별 모양을 지우고, 새로 생긴 작업표시줄은 `Apply`의 모양을 받는다. 이전 호스트의 호출은 `S_FALSE`.
- [ ] `WfTaskbarStyle_Normal`: 원래 채우기를 보이되 위쪽 선은 `hideTopLine`대로 한다.
- [ ] `WfTaskbarStyle_Blur`: 작업표시줄 뒤를 흐리게 하고 `tintArgb`를 얹는다. 투명 효과가 꺼져 있거나 만들 수 없으면 `tintArgb` 단색으로 보인다.
- [ ] 테스트: 작업표시줄 2개에 서로 다른 모양, `Apply`가 개별 모양을 지움, 없는 창은 `0x80070490`, 모든 모양에서 되돌리기. 가짜 작업표시줄과 가상 머신 탐색기 둘 다. 내보내기 확인은 함수 5개.

### Task 6: 상황 감지 (로직 담당)
- [ ] `TaskbarSituation`(BatterySaver, TaskView, Peek, Start, Search, Maximized, Visible)과 `TaskbarStateResolver.Resolve(TaskbarLooks, TaskbarSituation) : TaskbarState`. 테스트: 설계 8절의 우선순위 전부, 꺼진 상황은 건너뜀.
- [ ] 감지기: 작업표시줄마다(모니터 기준) 상황을 알려 준다. 켜진 상황에 필요한 WinEvent·전원 알림·`IAppVisibility`만 구독하고, 설정이 바뀌면 구독을 맞춘다. 숨은 창·최소화한 창·다른 가상 데스크톱의 창(cloaked)·도구 창·WindowFix 자신의 고정 탭은 "창"으로 세지 않는다. 다른 앱에 답을 기다리는 메시지를 보내지 않는다(`GetWindowText` 포함).
- [ ] `ApplyAsync(TaskbarLooks)`와 `Preview`를 구현한다. 모양이 실제로 바뀐 작업표시줄에만 `ApplyTo`를 부른다. 모니터 추가·제거와 탐색기 재시작 뒤에도 맞는 모양이어야 한다. `ITaskbarEngine`은 필요한 만큼 넓혀도 된다.
- [ ] 테스트: 가짜 감지기로 상황 전환, 모니터별로 다른 모양, 같은 모양이면 엔진 호출 없음, 이벤트가 한꺼번에 와도 마지막 상태만 적용, `Restore` 뒤에는 이벤트를 무시하고 구독도 해제.
- [ ] 이 PC에서 읽기 전용으로 확인한다: 아무것도 안 할 때 CPU 0%, 창을 끄는 동안의 부하. `TODO(situations)`를 없앤다.

### Task 7: 옵션 화면 (화면 담당)
- [ ] 카드가 켜지면 상황 7개를 목록으로 보여준다. 줄마다 이름, 지금 모양 요약(예: `투명 0%`), 켜기 스위치(바탕화면은 없음)가 있고, 누르면 그 자리에서 한 줄만 펼쳐진다. 이름: `바탕화면`, `창이 열려 있을 때`, `창을 최대화했을 때`, `시작 메뉴를 열었을 때`, `검색을 열었을 때`, `작업 보기를 열었을 때`, `배터리 절약 모드일 때`.
- [ ] 펼친 곳: `모양` [`기본` `불투명` `투명` `흐림` `아크릴`], `색` 견본 버튼, `진하기` 슬라이더(기본·불투명에서는 숨김, 색은 기본에서 숨김), `위쪽 얇은 선 보이기`. 꺼진 상황은 흐리게 보여주되 미리 고를 수 있다.
- [ ] `Controls/ColorPicker`: 채도·명도 사각형, 색상 막대, `#RRGGBB` 입력, 자주 쓰는 색 몇 개. 새 패키지 없이 만들고 두 테마에 맞춘다.
- [ ] 펼쳐서 바꾸는 동안 `Preview(상황)`, 접거나 설정 탭을 떠나거나 창을 닫으면 `Preview(null)`. 끄는 동안에는 저장하지 않고 손을 뗄 때 한 번 저장한다.
- [ ] 흐림·아크릴을 고른 상황이 있고 투명 효과가 꺼져 있으면 기존 안내 문구를 보여준다. 테마에 따라 색을 바꾸던 코드(`_light`)는 없앤다.
- [ ] `docs/ui-text.md`와 점검표를 새 옵션에 맞게 고친다. 라이트·다크 이미지: 전체 접힘, 바탕화면 펼침, 색 고르기 열림.
