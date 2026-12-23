# WindowFixTaskbar.dll

Makes the Windows 11 taskbar background transparent. WindowFix loads it and calls the four functions in
`TaskbarTap/include/wf_taskbar.h`; the same DLL also runs inside Explorer, where the taskbar is drawn.

```
WindowFix.exe                                       explorer.exe
  exports.cpp -> host_client.cpp  --- messages --->   server.cpp -> painter.cpp -> XAML shapes
              \-> injector.cpp    --- XAML Diagnostics loads the DLL ---> tap.cpp (finds the shapes)
```

- **Loading:** `InitializeXamlDiagnosticsEx`, the documented entry point of XAML Diagnostics (`xamlOM.h`).
- **Channel:** a message-only window created by Explorer, so an elevated WindowFix can reach it (`protocol.h`).
- **Host watch:** WindowFix hands Explorer a handle to its own process. When it is signalled, the original look returns.
  Calls of a host that another one has replaced change nothing and return `S_FALSE`.
- **Look:** our brush is laid over `Fill` as a finished animation. Windows' own value stays underneath and is never lost.

Nothing polls. Without a change on screen or a message from WindowFix, no thread of the DLL wakes up.

## Build

There is no local build. Push to a branch with `taskbar` in its name and `.github/workflows/taskbar-dll.yml` builds and
tests it. The green run's `WindowFixTaskbar` artifact goes to `src/WindowFix.Core/Taskbar/Native/` with `BUILD.txt`.

## Tests

- `unit_tests`: arguments, channel and host watch, without XAML.
- `integration_tests`: the real DLL against `fake_taskbar.exe`, a process with XAML islands that use the element names of
  the real taskbar. `--medium-target` runs that process without administrator rights while the tests keep theirs.
- `explorer_tests`: the real DLL in the real Explorer of the disposable CI machine (Windows Server 2025, build 26100). It
  refuses to run anywhere else, and says "not tested" when that machine has no XAML taskbar. Screenshots are kept as the
  `explorer-screenshots` artifact.

What only the real Explorer can show is listed in `docs/manual-test-checklist.md`.
