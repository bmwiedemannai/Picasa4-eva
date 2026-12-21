# Windows Crash Diagnostics Guide

This guide explains how to build, run, and inspect crash reports from the **opt-in** Windows diagnostics build of Picasa 4 (ever).

Normal release builds are completely unaffected — the diagnostics code and `.pdb` symbol file are only included when `ENABLE_CRASH_DIAGNOSTICS=ON` is enabled.

---

## 1. Download the diagnostics build from GitHub Actions

1. Go to the repository's **Actions** tab on GitHub.
2. Select **Build Windows Diagnostics** in the left sidebar.
3. Click **Run workflow** (choose the branch you want to test, usually `main`) and wait for the run to finish.
4. Download the **`Picasa4-eva-Windows-x64-Diagnostics`** artifact.
5. Extract `Picasa4-eva-Windows-x64-Diagnostics.zip` to a folder on your PC.
   - **Keep `Picasa4-eva.pdb` in the same folder as `Picasa4-eva.exe`.**

*(Workflow file: [`.github/workflows/build-windows-diagnostics.yml`](../.github/workflows/build-windows-diagnostics.yml))*

### Optional: build locally with CMake

```powershell
cmake -B build-diag -G Ninja `
  -DCMAKE_BUILD_TYPE=RelWithDebInfo `
  -DENABLE_CRASH_DIAGNOSTICS=ON `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.8.1\msvc2022_64"

cmake --build build-diag --config RelWithDebInfo --parallel
```

---

## 2. Reproduce the crash and collect the files

Run the extracted `Picasa4-eva.exe` from the diagnostics folder (close any normal instance first, since the app enforces a single running instance per user data directory).

When running with diagnostics enabled, files are written under:

```text
%LOCALAPPDATA%\Picasa 4 (ever)\
├── logs\
│   └── picasa4eva.log               # Rotating Qt log (rotates at 5 MB to .prev)
└── crashes\
    ├── crash_YYYYMMDD_HHMMSS.dmp    # Windows minidump (for WinDbg / Visual Studio)
    └── crash_YYYYMMDD_HHMMSS.txt    # Short summary (exception code, fault address, module)
```

---

## 3. Analyze the crash dump in WinDbg

1. Install **WinDbg** from the Microsoft Store.
2. Open WinDbg and choose **File → Open dump file**.
3. Select the `crash_YYYYMMDD_HHMMSS.dmp` file from `%LOCALAPPDATA%\Picasa 4 (ever)\crashes\`.
4. Run these commands in the WinDbg command box (make sure the working folder or `.sympath+` points to the folder containing `Picasa4-eva.pdb`):

```text
.sympath+ C:\path\to\Picasa4-eva-Diagnostics
.symfix+
.reload
!analyze -v
```

5. To inspect every thread's call stack (especially helpful if the app hung before crashing):

```text
~*k 20
```

Look for `Picasa4-eva!` frames in the stack trace — with `Picasa4-eva.pdb` loaded, WinDbg will show the exact source file, function, and line number.

---

## 4. Capturing a hang (before it crashes)

If the app freezes and does not exit:

1. Open **Task Manager → Details**.
2. Right-click **`Picasa4-eva.exe`**.
3. Click **Create dump file**.
4. Open the saved `.dmp` in WinDbg using the same commands above (`~*k 20` will show what each thread is waiting on).

---

## 5. Capturing dumps from a normal release build (no rebuild)

If you want Windows to permanently save crash dumps for the **normal** installed `Picasa4-eva.exe` (without cleaning them up from `WER\Temp`), run this once in an **Administrator** PowerShell:

```powershell
New-Item -Path "HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\Picasa4-eva.exe" -Force | Out-Null
New-ItemProperty -Path "HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\Picasa4-eva.exe" -Name "DumpFolder" -Value "$env:LOCALAPPDATA\Picasa4EvaDumps" -PropertyType ExpandString -Force | Out-Null
New-ItemProperty -Path "HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\Picasa4-eva.exe" -Name "DumpType" -Value 1 -PropertyType DWord -Force | Out-Null
```

*(Dumps saved this way won't resolve `Picasa4-eva.exe` source line numbers because the normal release build has no `.pdb`, though they still show the faulting DLL and thread states.)*
