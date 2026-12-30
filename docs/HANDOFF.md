# WindowFix 인수인계 (다른 PC·세션용)

- 갱신: 2026-12-30 (로딩 창 대신 본 창 고정)
- 저장소: https://github.com/Mino7406/WindowFix — 브랜치 `main`
- 이 문서는 사무실 PC 등 **이 대화를 모르는 다른 세션**이 바로 이어서 작업할 수 있게 쓴 것이다.

## 0. 지금 이어서 할 일 (2026-12-24 기준, 끝나면 이 절을 지울 것)
투명 작업표시줄, 최적화, 창 멈춤 수정은 v1.1.0으로 `main`에 들어갔다(브랜치 `feature/taskbar-transparency`를 합침). 테스트 324개 통과.
설계는 `docs/superpowers/specs/2026-12-23-taskbar-transparency-design.md`(8절이 최신), DLL은 `native/README.md`.

사용자가 정한 순서:
1. ~~코드 리뷰에서 나온 것 고치기~~ 끝남 (아래 "코드 리뷰에서 고친 것")
2. ~~`<Version>`을 1.1.0으로 올리고 시험용 exe 만들기~~ 끝남. `publish/`는 git에 없으므로 다른 PC에서는 다시 만든다: `dotnet publish src/WindowFix -c Release -r win-x64 -o publish`
3. **← 남은 일. 실제 작업표시줄 시험**: `docs/manual-test-checklist.md` 18~48번 중 결과 칸이 빈 것. 사용자가 2026-12-24에 시험을 다 끝내기 전에 릴리스하라고 지시해서, **재부팅(27, 48), 메이플스토리(35), 모니터 뽑기(23)는 확인하지 못한 채 v1.1.0을 올렸다.** 문제가 나오면 고쳐서 v1.1.1로 올린다. WindowFix를 끄고 켜는 것은 사용자에게 부탁한다(관리자 권한으로 돌 수 있음).
4. ~~`main`에 병합~~ 끝남 (2026-12-24, 사용자 지시)
5. ~~릴리스 `v1.1.0`~~ 끝남 (2026-12-24, 사용자 지시)

v1.1.1 (2026-12-24, 사용자 지시로 `main`에 병합하고 릴리스):
- 사무실 PC에서 "최대화했을 때 흐림이 안 된다"는 신고 → 버그가 아니라 Windows "투명 효과"가 꺼져 있었다. 그때 진하기 0%인 흐림·아크릴은 [투명]과 똑같이 보인다. 카드 맨 위 안내만으로는 알아채기 어려워서 모양 버튼 바로 밑에 안내와 [Windows 설정 열기] 버튼을 넣었다(`TaskbarTheme.LossOf`). 버튼이 색 설정을 여는 것은 일반 권한에서 확인했고, 관리자 권한으로 실행 중일 때와 투명 효과를 켰을 때 사무실 PC에서 실제로 흐려지는지는 확인하지 못했다(점검표 25번).

v1.1.2 (2026-12-24, 사용자 지시로 `main`에 병합하고 릴리스):
- "최대화하면 작업표시줄이 0.5~1초 늦게 바뀌는 느낌" (사무실 PC, 투명 효과를 켜니 흐림은 잘 됨). 사용자는 꺼진 Chrome을 켜고 있었고, 클릭 뒤 0.6~0.95초는 Chrome이 켜지는 시간이었다. 창이 뜬 뒤의 0.03~0.26초가 우리 몫: 그동안 CPU가 100%라 감지 스레드와 스레드 풀이 줄을 섰다. → 감지 스레드와 작업자 스레드를 `ThreadPriority.Highest`로, 감지 간격 80 → 30ms(가라앉은 뒤 다시 보기는 80ms 그대로), 묶음 대기 50 → 20ms.
- 같은 Chrome 실행 12번에서 창이 뜬 뒤 DLL에 보내기까지: 1.1.1은 중간값 86ms·최악 216ms, 고친 뒤 43ms·68ms. CPU 사용량은 같다. 그 뒤 탐색기가 그리는 시간은 그대로다. 실제 작업표시줄에서 끝까지는 아직 재지 못했다.

v1.1.3 (2026-12-30, 사용자 지시로 릴리스):
- "창 고정이 켜져 있는데 디스코드가 고정되지 않는다" → 부팅 때 디스코드 로딩 창(`Discord Updater`, 같은 exe와 클래스)이 먼저 고정됐다. 디스코드는 본 창을 띄우고 0.1초 뒤에 로딩 창을 닫는데, 본 창이 뜬 순간에는 자리가 차 있어서 무시했고 로딩 창이 닫힌 뒤에는 다시 찾지 않았다. 본 창이 부팅 복원이 끝나기 전에 뜨면 괜찮아서 가끔만 생겼다.
- → `WinEventLockService`가 최근에 뜬 창을 기억했다가, 고정된 창이 닫히면 그 전 5초 안에 뜬 창을 다시 본다. 더 오래 열려 있던 창은 그대로 둔다(고정한 브라우저 창을 닫을 때 다른 브라우저 창이 끌려오지 않게).
- 같은 순서로 창을 띄우는 시험용 프로그램에서는 고치기 전에 실패, 고친 뒤에 성공했다. 진짜 디스코드를 껐다 켜는 것과 재부팅(점검표 11번)은 아직 확인하지 못했다.

### 코드 리뷰에서 고친 것
모두 실패하는 테스트를 먼저 쓰고 고쳤다. 실제 탐색기에서 확인한 것은 시험 목록의 결과 칸을 본다. `TaskbarFeature`와 `AppHost`의 연결 부분에는 여전히 자동 테스트가 없다.
- A. 투명 작업표시줄만 켠 사람의 창이 부팅 때 움직이던 것 → `StartupSequence.PresetToRestore`: 창 고정이나 시작 배치가 켜져 있을 때만 복원.
- B. 연결 도중 탐색기가 끝나면 기능이 꺼지던 것 → `0x80070578`이거나 작업표시줄 창이 바뀌었으면 다시 연결(최대 3번).
- C. 창이 닫힌 채 실패하면 이유를 알 수 없던 것 → `AppSettings.TaskbarFailed`로 저장하고 다음에 카드에 보여 줌. 스위치를 다시 켜면 지움.
- D. 나중에 켠 TranslucentTB 위에 우리 모양이 남던 것 → 그때도 `Restore()`. TranslucentTB가 켜진 것은 다음에 모양을 적용할 때 알게 된다.
- E. 연결 중에 껐다 켜면 "바탕화면" 모양이 나오던 것 → `_readings`는 감시를 멈출 때 비움.
- F. 모르는 모양 이름 때문에 설정 전체가 초기화되던 것 → `TaskbarStyleConverter`가 기본값(투명)으로 읽고, 빠진 모양은 `ConfigStore`가 채움.
- G (리뷰에 없던 것). **껐다 켠 뒤 두 번째로 끄면 원래 모습으로 돌아오지 않던 것** → 적용할 때마다 `_mayBeChanged`를 켬.
- H (리뷰에 없던 것). 껐다가 바로 켜면 센서가 지금 상황을 다시 알려 주지 않던 것 → `WindowsTaskbarSensor`가 값 비교 대신 변경 횟수(`_changes`)를 봄.

### 실제 시험 결과 (2026-12-23 밤, 집 PC, Windows 빌드 26200, 모니터 2대, 관리자 권한)
버전 2 DLL과 상황별 모양이 실제 작업표시줄에서 동작한다. 번호별 결과는 `docs/manual-test-checklist.md`의 결과 칸에 있다. 칸이 빈 것은 아직 안 해 본 것이다.
- **고침(12-24): WindowFix의 모양이 보이는 동안 TranslucentTB를 켰다가 끄면 그때의 색이 작업표시줄에 남던 문제.** TranslucentTB가 우리 브러시를 원래 배경으로 기억했다가 끝날 때 써넣는 것이 원인이었다(테스트로 재현함). 이제 DLL이 자기 브러시를 알아보고 마지막으로 본 Windows의 배경으로 되돌린다(`native/README.md`의 Other tools). 새 DLL은 Actions run 51363830337, 해시 `007a33db…`. 실제 TranslucentTB로 두 순서(WindowFix가 먼저 물러난 경우, TranslucentTB가 먼저 꺼진 경우)를 확인했고 원래대로 돌아왔다(보조 모니터는 두 번째 순서에서만 봄). TranslucentTB는 작업 관리자처럼 강제로 끝냈다. 트레이에서 끝내는 것은 확인하지 않았다.
  - 남은 한계: 같은 탐색기에서 TranslucentTB를 한 번이라도 켠 뒤, WindowFix의 모양이 보이는 동안 Windows의 밝은/어두운 테마를 바꾸고, 다시 TranslucentTB를 켰다 끄면 바꾸기 전 테마의 배경이 나올 수 있다. 탐색기를 다시 시작하면 풀린다.
  - 전 시험용 exe를 쓴 탐색기에는 예전 DLL이 남아 있고 새 exe가 그것을 그대로 쓴다. 새 DLL을 시험하려면 탐색기를 다시 시작하거나 재부팅한다.
- 1분 안에 탐색기를 세 번 다시 시작하면 Windows 11(26200)의 새 탐색기가 시작 도중 약 10초 멈춘다(Shell-Core 기록에서 확인). WindowFix DLL이 들어가기 전에 멈추므로 WindowFix 때문이 아니다. 29번을 다시 할 때는 재시작 사이를 15초 이상 둔다.
- 아직 안 해 본 것: 23번의 모니터 뽑기, 24, 25, 27, 31, 32, 35, 38, 42, 45, 48번. 이 중 재부팅(27, 48), 메이플스토리(35), 모니터 뽑기(23), 배터리 절약(42, 노트북)은 사용자가 직접 해야 한다.

시험 때 함께 볼 것:
- 창 멈춤이 사라졌는지: "항상 관리자"로 켠 상태에서 다른 프로그램이 CPU를 많이 쓸 때 모양 버튼과 진하기 막대를 움직여 본다. 시작 기록(`%APPDATA%\WindowFix\startup.log`)에 `priority was low, raised to normal`이 있어야 한다.
- 메모리와 부팅 직후 시작 시간: 압축을 꺼서 메모리는 크게 줄지만 디스크에서 새로 읽는 첫 시작은 약 0.3초 늦다. 부팅 직후 값은 아직 재지 못했다.

사용자가 정한 것: 카드 이름은 "투명 작업표시줄 켜기", 옵션은 TranslucentTB와 같게(엿보기 버튼, 로그·설정 파일 메뉴, 프로그램별 규칙, 흐림 정도는 뺌), exe 압축은 끔. ReadyToRun은 효과가 0.03초뿐이라 넣지 않음. TranslucentTB는 GPL-3.0이므로 코드와 번역을 가져오지 않는다.

사무실 PC 상태: `publish/WindowFix.exe`는 첫 시험 버전(`3b0d61a`)이고 원래 v1.0.8은 `publish/backup-1.0.8/`에 있다. 그 PC의 탐색기에는 버전 1 DLL이 들어 있을 수 있어서, 거기서 시험하려면 새 exe로 바꾼 뒤 한 번 재부팅해야 한다. 첫 시험 버전을 실행한 적 없는 PC는 재부팅이 필요 없다.

집 PC 상태: 평소 쓰는 v1.0.8은 `%LOCALAPPDATA%\Programs\WindowFix`에 있고, 시험용 1.1.0은 `publish/WindowFix.exe`에 있다(전에 있던 exe는 `publish/backup-1.0.8/`). TranslucentTB가 설치되어 켜져 있으므로 34번과 47번 말고는 끄고 시험한다. 시험용 exe를 켜면 Windows 시작 등록이 그 경로로 바뀐다. 시험이 끝나면 평소 쓰는 exe를 한 번 켜서 되돌린다.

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
- 테스트: `dotnet test` (현재 340개 전부 통과. 통합 테스트는 실제 창을 잠깐 띄움)
- 실행(개발): `dotnet run --project src/WindowFix`
- 배포 exe: `dotnet publish src/WindowFix -c Release -r win-x64 -o publish` → `publish/WindowFix.exe` 하나(자체 포함, 약 157MB. 메모리를 96 → 39.5MB로 줄이려고 압축을 끔, 2026-12-23 사용자 결정. 다시 켤 때는 약 0.17초 빠르고, 디스크에서 새로 읽을 때는 약 0.28초 느림)
  - 화면 문구 목록: `docs/ui-text.md` (문구 239개, 파일:줄 링크. 문구를 바꾼 뒤에는 다시 뽑아 줄 것)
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
