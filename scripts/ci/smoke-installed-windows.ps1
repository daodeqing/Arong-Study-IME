param(
    [Parameter(Mandatory = $true)][string]$InstallerPath,
    [Parameter(Mandatory = $true)][string]$LogDirectory,
    [switch]$ProtocolOnly,
    [switch]$SentenceTranslation
)

$ErrorActionPreference = 'Stop'
if (-not $IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Run this installer smoke test on a disposable GitHub-hosted Windows runner.'
}

$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$installer = (Resolve-Path -LiteralPath $InstallerPath).Path
$logs = (New-Item -ItemType Directory -Force -Path $LogDirectory).FullName
$scratch = (New-Item -ItemType Directory -Path (Join-Path $env:RUNNER_TEMP ([Guid]::NewGuid().ToString()))).FullName
$data = Join-Path $scratch 'data'
$setupLog = Join-Path $logs 'setup.log'
$summary = Join-Path $logs 'runtime.txt'
$productKey = 'HKLM:\SOFTWARE\ArongStudyIme\ArongStudyIme'
$settingsTrace = Join-Path $scratch 'ArongStudyIme-settings-startup.log'
$startedAt = Get-Date

if (Test-Path -LiteralPath $productKey) {
    throw 'An existing Arong Study IME installation is registered on this runner.'
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class ArongInstallSmokeWindow
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowName);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr SendMessageTimeout(IntPtr window, uint message, UIntPtr wParam, IntPtr lParam,
                                                    uint flags, uint timeoutMs, out UIntPtr result);
}
'@

function Assert-Running([Diagnostics.Process]$Process) {
    if ($Process.HasExited) {
        throw ('PID {0} exited with code {1} (0x{1:X8}).' -f $Process.Id, $Process.ExitCode)
    }
}

function Wait-ForWindow(
    [Diagnostics.Process]$Process,
    [string]$WindowClass,
    [string]$WindowTitle,
    [switch]$Visible,
    [string]$ReadyTrace
) {
    $deadline = [Diagnostics.Stopwatch]::StartNew()
    while ($deadline.Elapsed.TotalSeconds -lt 30) {
        Assert-Running $Process
        $title = if ($WindowTitle) { $WindowTitle } else { [NullString]::Value }
        $window = [ArongInstallSmokeWindow]::FindWindow($WindowClass, $title)
        if ($window -ne [IntPtr]::Zero) {
            [uint32]$owner = 0
            [void][ArongInstallSmokeWindow]::GetWindowThreadProcessId($window, [ref]$owner)
            if ($owner -eq $Process.Id -and (-not $Visible -or [ArongInstallSmokeWindow]::IsWindowVisible($window))) {
                if (-not $ReadyTrace -or ((Test-Path -LiteralPath $ReadyTrace) -and
                    (Select-String -LiteralPath $ReadyTrace -Pattern 'ui: native window shown' -SimpleMatch -Quiet `
                        -ErrorAction SilentlyContinue))) {
                    return $window
                }
            }
        }
        Start-Sleep -Milliseconds 100
    }
    Assert-Running $Process
    throw "PID $($Process.Id) did not create its expected $WindowClass window within 30 seconds."
}

function Get-TipPath([Microsoft.Win32.RegistryView]$View) {
    $localMachine = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $View)
    try {
        $key = $localMachine.OpenSubKey('SOFTWARE\Classes\CLSID\{7B7C69A5-A68D-5CF5-AA75-7DCFC38C9A4D}\InprocServer32')
        if ($null -ne $key) {
            try { return $key.GetValue('') } finally { $key.Dispose() }
        }
    } finally {
        $localMachine.Dispose()
    }
}

$setup = $null
$server = $null
$settings = $null
$previousEnvironment = @{}
try {
    Get-FileHash -Algorithm SHA256 -LiteralPath $installer | Format-List | Out-File -FilePath $summary
    foreach ($runtime in @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')) {
        $runtimeFile = Get-Item -LiteralPath (Join-Path "$env:SystemRoot\System32" $runtime) -ErrorAction SilentlyContinue
        "$runtime $($runtimeFile.VersionInfo.FileVersion)" | Add-Content -LiteralPath $summary
    }

    # Exercise registry-based discovery of the installed data and all DLLs beside the installed EXE.
    foreach ($name in @('ARONG_STUDY_IME_DATA_DIR', 'ARONG_STUDY_IME_CONFIG_DIR')) {
        $previousEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
        [Environment]::SetEnvironmentVariable($name, $null)
    }

    $probes = [ordered]@{}
    $probeSource = Join-Path $repo 'tests/pipe-probe'
    $contracts = Join-Path $repo 'engine/contracts'
    foreach ($architecture in @('Win32', 'x64')) {
        $probeBuild = Join-Path $scratch "probe-$architecture"
        cmake -S $probeSource -B $probeBuild -A $architecture "-DMSIME_CONTRACTS_DIR=$contracts"
        if ($LASTEXITCODE -ne 0) { throw "Probe configure failed for $architecture." }
        cmake --build $probeBuild --config Release --parallel
        if ($LASTEXITCODE -ne 0) { throw "Probe build failed for $architecture." }
        $probes[$architecture] = Join-Path $probeBuild 'Release/msime-ipc-probe.exe'
    }

    $setupArgs = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$setupLog`"", "/DATADIR=`"$data`"")
    $setup = Start-Process -FilePath $installer -ArgumentList $setupArgs -PassThru
    if (-not $setup.WaitForExit(180000)) {
        throw 'The installer did not finish within 180 seconds.'
    }
    if ($setup.ExitCode -ne 0) {
        throw "The installer exited with code $($setup.ExitCode). See $setupLog."
    }

    $installed = Get-ItemProperty -LiteralPath $productKey
    $serverPath = Join-Path $env:ProgramFiles 'ArongStudyIme\server\ArongStudyImeServer.exe'
    if ($installed.ServerPath -ne $serverPath -or $installed.DataDir -ne $data) {
        throw "Unexpected install paths. Server: $($installed.ServerPath). Data: $($installed.DataDir)."
    }
    foreach ($file in @('config.toml', 'msime.db')) {
        if (-not (Test-Path -LiteralPath (Join-Path $data $file) -PathType Leaf)) {
            throw "Full installer did not install $file."
        }
    }
    if ($SentenceTranslation) {
        $configPath = Join-Path $data 'config.toml'
        $config = Get-Content -Raw -LiteralPath $configPath
        $expected = @('(?m)^sentence_translation = false\r?$', '(?m)^tsf_preedit_style = "raw"\r?$',
                      '(?m)^default_ime_mode = "chinese"\r?$', '(?m)^schema = "quanpin"\r?$')
        foreach ($line in $expected) {
            if ($config -notmatch $line) { throw "Unexpected initial configuration at expected setting $line" }
        }
        $config = $config -replace '(?m)^sentence_translation = false(?=\r?$)', 'sentence_translation = true'
        Set-Content -LiteralPath $configPath -Value $config -Encoding utf8NoBOM -NoNewline
        'Enabled sentence translation for raw preedit, Chinese input, and Quanpin.' | Add-Content -LiteralPath $summary
    }
    foreach ($view in @('Registry64', 'Registry32')) {
        $tip = Get-TipPath $view
        "TSF $view $tip" | Add-Content -LiteralPath $summary
        if (-not $tip -or -not (Test-Path -LiteralPath $tip -PathType Leaf)) {
            throw "No existing TSF DLL registered in $view."
        }
    }

    $serverDirectory = Split-Path $serverPath
    $server = Start-Process -FilePath $serverPath -ArgumentList '--watchdog-managed' -WorkingDirectory $serverDirectory -PassThru
    $null = Wait-ForWindow $server 'ArongStudyIme_windows' 'ArongStudyImecandwnd'
    "Server window ready in PID $($server.Id)." | Add-Content -LiteralPath $summary

    $probeArgs = @()
    if (-not $ProtocolOnly) { $probeArgs += '--check-pinyin' }
    foreach ($architecture in $probes.Keys) {
        $probe = $probes[$architecture]
        & $probe @probeArgs 2>&1 | Tee-Object -FilePath (Join-Path $logs "ipc-$architecture.log")
        if ($LASTEXITCODE -ne 0) { throw "Installed Server IPC probe failed for $architecture." }
        Assert-Running $server
    }

    if (Get-Command Get-WinUserLanguageList -ErrorAction SilentlyContinue) {
        Get-WinUserLanguageList | Format-List LanguageTag, InputMethodTips | Out-File -Append -FilePath $summary
    }
    $editArguments = @()
    if ($SentenceTranslation) { $editArguments += '--sentence-translation' }
    $editFailed = $false
    foreach ($architecture in $probes.Keys) {
        $editProbe = Join-Path (Split-Path $probes[$architecture]) 'registered-tsf-edit-probe.exe'
        & $editProbe @editArguments 2>&1 | Tee-Object -FilePath (Join-Path $logs "registered-edit-$architecture.log")
        $editResult = $LASTEXITCODE
        if ($editResult -ne 0) { $editFailed = $true }
        "Registered TSF Win32 EDIT $architecture exit $editResult" | Tee-Object -FilePath $summary -Append
        Assert-Running $server
    }

    if ($SentenceTranslation) {
        foreach ($architecture in $probes.Keys) {
            & $probes[$architecture] --check-sentence-pinyin 2>&1 |
                Tee-Object -FilePath (Join-Path $logs "ipc-sentence-$architecture.log")
            if ($LASTEXITCODE -ne 0) {
                "Installed Server sentence IPC $architecture exit $LASTEXITCODE" | Add-Content -LiteralPath $summary
                $editFailed = $true
            }
            Assert-Running $server
        }
    }

    $settingsPath = Join-Path $serverDirectory 'ArongStudyImeSettings.exe'
    $settings = Start-Process -FilePath $settingsPath -WorkingDirectory $serverDirectory -PassThru -Environment @{
        METASEQUOIA_IME_SETTINGS_TRACE = '1'
        TEMP = $scratch
        TMP = $scratch
    }
    $settingsWindow = Wait-ForWindow $settings 'ArongStudyImeSettingsWindow' $null -Visible -ReadyTrace $settingsTrace
    "Settings window visible in PID $($settings.Id)." | Add-Content -LiteralPath $summary

    # The same WM_APP + 2 message that an installed Settings --about invocation
    # sends to the existing window. Dispatch it synchronously so a page-switch
    # crash or hang cannot be mistaken for a successful secondary process exit.
    [UIntPtr]$messageResult = [UIntPtr]::Zero
    $dispatched = [ArongInstallSmokeWindow]::SendMessageTimeout(
        $settingsWindow, 0x8002, [UIntPtr]::Zero, [IntPtr]::Zero, 0x23, 10000, [ref]$messageResult)
    Assert-Running $settings
    if ($dispatched -eq [IntPtr]::Zero) {
        throw 'The installed Settings window did not finish switching to the About page.'
    }
    $null = Wait-ForWindow $settings 'ArongStudyImeSettingsWindow' $null -Visible
    'Settings survived the native About page switch.' | Add-Content -LiteralPath $summary
    if ($editFailed) { throw 'At least one registered TSF EDIT probe did not pass.' }
    Write-Host 'Installed Server answered IPC in both architectures. Settings opened and switched pages.'
} catch {
    $_ | Out-String | Add-Content -LiteralPath $summary
    throw
} finally {
    foreach ($process in @($settings, $server, $setup)) {
        if ($null -ne $process -and -not $process.HasExited) {
            Stop-Process -InputObject $process -Force -ErrorAction SilentlyContinue
        }
    }
    if (Test-Path -LiteralPath $settingsTrace) {
        Copy-Item -LiteralPath $settingsTrace -Destination $logs
    }
    $serverLogs = Join-Path $data 'logs'
    if (Test-Path -LiteralPath $serverLogs) {
        Copy-Item -LiteralPath $serverLogs -Destination (Join-Path $logs 'server-logs') -Recurse
    }
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Id = 1000, 1001; StartTime = $startedAt } -MaxEvents 30 `
        -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'ArongStudyIme' } |
        Format-List TimeCreated, Id, Message |
        Out-File -FilePath (Join-Path $logs 'application-events.txt')
    foreach ($name in $previousEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $previousEnvironment[$name])
    }
}
