$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('msime-package-' + [Guid]::NewGuid())
function Write-Fixture([string]$Relative, [string]$Text = 'fixture') {
    $path = Join-Path $fixture $Relative
    New-Item -ItemType Directory -Force -Path (Split-Path $path) | Out-Null
    [IO.File]::WriteAllText($path, $Text)
}
try {
    $installer = Join-Path $fixture 'installer'
    New-Item -ItemType Directory -Force -Path $installer | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '../Prepare-PackageFiles.ps1') $installer
    Copy-Item (Join-Path $PSScriptRoot '../msime_setup.iss') $installer
    Copy-Item (Join-Path $PSScriptRoot '../default_config') $installer -Recurse
    foreach ($file in @(
        'server/build-release/bin/Release/ArongStudyImeServer.exe',
        'server/build-release/bin/Release/ArongStudyImeServer.pdb',
        'server/build-release/bin/Release/ArongStudyImeDictionaryReplay.exe',
        'server/build-release/bin/Release/ArongStudyImeDictionaryReplay.pdb',
        'server/build-release/bin/Release/ArongStudyImeServerTests.exe',
        'server/build-release/bin/Release/ArongStudyImeServerTests.pdb',
        'server/build-release/bin/Release/test_webview_contract.exe',
        'server/build-release/bin/Release/test_webview_contract.pdb',
        'windows/build32-release/Release/ArongStudyImeTsf.dll',
        'windows/build32-release/Release/ArongStudyImeTsf.pdb',
        'windows/build64-release/Release/ArongStudyImeTsf.dll',
        'windows/build64-release/Release/ArongStudyImeTsf.pdb',
        'THIRD_PARTY_NOTICES.txt',
        'LICENSE',
        'server/assets/config/config.toml',
        'server/src/resource/MetasequoiaIME.ico',
        'windows/image/msime.ico',
        'MetasequoiaImeDict/out/msime.db',
        'language-model/sc.lm',
        'language-model/NOTICE.md',
        'server/assets/settings/arrow.svg',
        'server/assets/settings/sidebar/about.svg',
        'skins/default/fluent/skin.toml',
        'skins/default/canvas/skin.toml'
    )) { Write-Fixture $file }
    New-Item -ItemType Directory -Force -Path (Join-Path $fixture 'omarchy/scripts') | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '../../omarchy/scripts/build_cet_bin.py') (Join-Path $fixture 'omarchy/scripts/build_cet_bin.py')
    Write-Fixture 'server/assets/vocabulary/cet.json' '{"schema":1,"entries":[{"word":"environment","level":"CET4","phonetic":"in-vai-ren-ment","pos":"n.","gloss":"环境","forms":["environments"]}]}'
    Write-Fixture 'server/assets/vocabulary/ECDICT-LICENSE.txt' 'MIT'
    Write-Fixture 'skins/demo-skin/skin.toml' "schema_version = 1`nid = `"demo-skin`"`n"
    Write-Fixture 'skins/demo-skin/assets/background.png' 'png'
    Write-Fixture 'skins/unverified/skin.toml' "schema_version = 1`nid = `"unverified`"`n[license]`nassets = `"UNVERIFIED-DEMO-ONLY`"`n"
    Write-Fixture 'server/assets/tables/pinyin.txt' 'xing'
    Write-Fixture 'MetasequoiaImeDict/out/dictionary-manifest.json' '{"manifest_version":1}'
    $english = Join-Path $fixture 'MetasequoiaImeDict/out/english.db'
    python -c "import sqlite3,sys; sqlite3.connect(sys.argv[1]).execute('CREATE TABLE english_words(word TEXT,display TEXT,weight INTEGER,PRIMARY KEY(word,display))')" $english
    if ($LASTEXITCODE -ne 0) { throw 'Failed to create packaging fixture' }
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TargetVersion '2026.9.1' -IncludeSymbols
    foreach ($file in @('app_data/assets/settings/arrow.svg', 'app_data/assets/settings/sidebar/about.svg',
                         'app_data/assets/vocabulary/cet.bin', 'app_data/assets/vocabulary/ECDICT-LICENSE.txt',
                         'app_data/dictionary-manifest.json',
                         'app_data/sc.lm', 'app_data/libime-lm-NOTICE.md',
                         'tsf_dll/32/ArongStudyImeTsf.dll', 'tsf_dll/32/ArongStudyImeTsf.pdb',
                         'tsf_dll/64/ArongStudyImeTsf.dll', 'tsf_dll/64/ArongStudyImeTsf.pdb',
                         'server_exe/ArongStudyImeServer.pdb',
                         'server_exe/ArongStudyImeDictionaryReplay.pdb',
                         'default_skins/fluent/skin.toml',
                         'THIRD_PARTY_NOTICES.txt', 'LICENSE.txt', 'ArongStudyImeTip.ico')) {
        if (-not (Test-Path (Join-Path $installer $file))) { throw "Missing packaged file: $file" }
    }
    if (Test-Path (Join-Path $installer 'app_data/assets/vocabulary/cet.json')) {
        throw 'Raw cet.json must not be staged alongside compiled cet.bin'
    }
    # 语言配置图标必须在 TSF DLL 的 regserver 之前装好：DLL 注册时才看得到它，否则又会把图标
    # 注册成随版本目录变化的 DLL 路径。32 位、64 位 DLL 各自找自己的上一级目录，两份都要有。
    $issForIcon = [IO.File]::ReadAllText((Join-Path $installer 'msime_setup.iss'))
    $dllEntry = $issForIcon.IndexOf('Source: "{#MySourceRoot}\tsf_dll\')
    foreach ($root in @('{#MyTsfRoot32}', '{#MyTsfRoot64}')) {
        $iconEntry = [regex]::Match($issForIcon,
            'Source: "\{#MySourceRoot\}\\ArongStudyImeTip\.ico";\s*\\\s*DestDir: "' + [regex]::Escape($root) + '";')
        if (-not $iconEntry.Success) { throw "ArongStudyImeTip.ico is not installed to $root" }
        if ($dllEntry -lt 0 -or $iconEntry.Index -gt $dllEntry) {
            throw "ArongStudyImeTip.ico for $root must be installed before the TSF DLL entries"
        }
    }
    # CS2 等 Trusted Mode 游戏只放行系统目录下的签名 DLL，TSF DLL 装回 Program Files 就进不了游戏。
    foreach ($arch in @('32', '64')) {
        if ($issForIcon -notmatch ('Source: "\{#MySourceRoot\}\\tsf_dll\\' + $arch + '\\\*\.dll";\s*\\\s*DestDir: "\{#MyTsfRoot' + $arch + '\}\\')) {
            throw "The $arch-bit TSF DLL must be installed under MyTsfRoot$arch"
        }
    }
    if ($issForIcon -notmatch '#define MyTsfRoot64\s+"\{sys\}\\IME\\' -or $issForIcon -notmatch '#define MyTsfRoot32\s+"\{syswow64\}\\IME\\') {
        throw 'MyTsfRoot32/MyTsfRoot64 must point into the system directories'
    }
    # 内置皮肤清单落在数据目录的 skins 下，那是用户目录（外部皮肤也在里面），卸载时不能删；
    # 它若经 app_data 暂存，就得进 IsShippedAppDataItem 名单，卸载会把整个 skins 带走。
    if (Test-Path (Join-Path $installer 'app_data/skins')) { throw 'Default skin settings were staged under app_data' }
    $issText = [IO.File]::ReadAllText((Join-Path $installer 'msime_setup.iss'))
    # 内置皮肤清单承载出厂外观，每次安装都要整份覆盖，否则老用户永远拿不到外观修正。
    if ($issText -notmatch '(?s)Source: "\{#MySourceRoot\}\\default_skins\\\*";[^\r\n]*\\\s*DestDir: "\{code:GetDataDir\}\\skins\\default";[^\r\n]*\\\s*Flags: ignoreversion') {
        throw 'Default skin manifests must be installed to skins\default with ignoreversion (overwritten on every install)'
    }
    if (-not (Test-Path (Join-Path $installer 'default_skins/canvas/skin.toml'))) { throw 'Missing packaged file: default_skins/canvas/skin.toml' }
    foreach ($excluded in @('bundled_skins', 'bundled_skins.manifest')) {
        if (Test-Path (Join-Path $installer $excluded)) { throw "Staged obsolete external skin files: $excluded" }
    }
    if ($issText -match 'bundled_skins|BackupChangedBundledSkins') {
        throw 'Installer must leave external skin directories alone'
    }
    # 数据目录不归输入法单独所有时（旧版安装器把标记写进了用户原有的文件夹，#537），卸载只按
    # IsShippedAppDataItem 等名单删。包里新增了顶层条目而名单没跟上，卸载就会把它漏在用户目录里。
    $iss = [IO.File]::ReadAllText((Join-Path $installer 'msime_setup.iss'))
    $shippedBody = [regex]::Match($iss, '(?s)function IsShippedAppDataItem\(.*?\r?\nend;').Value
    if (-not $shippedBody) { throw 'msime_setup.iss is missing IsShippedAppDataItem' }
    $shipped = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($literal in [regex]::Matches($shippedBody, "CompareText\(\s*FileName\s*,\s*'([^']+)'")) {
        [void]$shipped.Add($literal.Groups[1].Value)
    }
    foreach ($entry in Get-ChildItem -LiteralPath (Join-Path $installer 'app_data') -Force) {
        if (-not $shipped.Contains($entry.Name)) {
            throw "app_data\$($entry.Name) 不在 msime_setup.iss 的 IsShippedAppDataItem 名单里"
        }
    }
    # user_dict.dat 是 role=user 的可写文件，清单里 profiles 为空。装进资源目录会把用户
    # 自造词顶掉，而且每次升级顶一次，所以它必须由引擎在用户数据目录下自建。
    if (Test-Path (Join-Path $installer 'app_data/user_dict.dat')) { throw 'Packaged the writable user dictionary' }
    foreach ($testFile in @(
        'server_exe/ArongStudyImeServerTests.exe',
        'server_exe/ArongStudyImeServerTests.pdb',
        'server_exe/test_webview_contract.exe',
        'server_exe/test_webview_contract.pdb'
    )) {
        if (Test-Path (Join-Path $installer $testFile)) { throw "Packaged a test file: $testFile" }
    }
    # 默认不带符号：PDB 是安装包体积和打包耗时的大头，只有显式 -IncludeSymbols 才进包。
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TargetVersion '2026.9.1'
    foreach ($file in @('app_data/assets/settings/sidebar/about.svg',
                         'tsf_dll/32/ArongStudyImeTsf.dll', 'tsf_dll/64/ArongStudyImeTsf.dll',
                         'server_exe/ArongStudyImeServer.exe')) {
        if (-not (Test-Path (Join-Path $installer $file))) { throw "Missing packaged file: $file" }
    }
    $stagedSymbols = @(
        Get-ChildItem -LiteralPath (Join-Path $installer 'server_exe'), (Join-Path $installer 'tsf_dll') `
            -Recurse -File -Filter '*.pdb'
    )
    if ($stagedSymbols.Count -gt 0) {
        throw "Packaged symbols without -IncludeSymbols: $($stagedSymbols.Name -join ', ')"
    }
    $serverPdbFixture = Join-Path $fixture 'server/build-release/bin/Release/ArongStudyImeServer.pdb'
    Remove-Item $serverPdbFixture -Force
    $rejected = $false
    try { & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture } catch { $rejected = $_.Exception.Message -match 'PDB' }
    if (-not $rejected) { throw 'Missing production PDB was accepted' }
    [IO.File]::WriteAllText($serverPdbFixture, 'fixture')
    $database = Join-Path $installer 'app_data/msime.db'
    [IO.File]::WriteAllText($database, 'preserved user data')
    # 轻量包不清空 app_data：旧版本留下的 html\（WebView2 页面）必须被清掉，否则会被打进包里。
    $legacyHtml = Join-Path $installer 'app_data/html/webview2/shared/runtime.js'
    New-Item -ItemType Directory -Force -Path (Split-Path $legacyHtml) | Out-Null
    [IO.File]::WriteAllText($legacyHtml, 'stale')
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TsfDirectory windows -ServerDirectory server -NoticesDirectory . -Light
    if ([IO.File]::ReadAllText($database) -ne 'preserved user data') { throw 'Light package replaced dictionary data' }
    if (-not (Test-Path (Join-Path $installer 'app_data/assets/settings/sidebar/about.svg'))) { throw 'Light package lost settings assets' }
    if (Test-Path (Join-Path $installer 'app_data/html')) { throw 'Light package kept the retired html directory' }
    # 完整包必须带 sc.lm。缺了它引擎是静默降级的：整句候选只是变差，不会报错，所以打包
    # 这一步是唯一能挡住它的地方。轻量包本来就不带数据文件，不受影响。
    $languageModelFixture = Join-Path $fixture 'language-model/sc.lm'
    Remove-Item $languageModelFixture -Force
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TsfDirectory windows -ServerDirectory server -NoticesDirectory . -Light
    $rejected = $false
    try { & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture } catch { $rejected = $_.Exception.Message -match 'sc\.lm' }
    if (-not $rejected) { throw 'Missing language model was accepted' }
    [IO.File]::WriteAllText($languageModelFixture, 'fixture')
    Remove-Item (Join-Path $fixture 'server/assets/settings') -Recurse -Force
    $rejected = $false
    try { & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TsfDirectory windows -ServerDirectory server -NoticesDirectory . } catch { $rejected = $_.Exception.Message -match '设置窗口图片资源' }
    if (-not $rejected) { throw 'Missing settings assets were accepted' }
    if ([IO.File]::ReadAllText($database) -ne 'preserved user data') { throw 'Rejected package damaged previous staging' }
    Write-Host 'Full/light package contracts, provenance, exclusions and failure staging passed'
} finally {
    if (Test-Path $fixture) { Remove-Item $fixture -Recurse -Force }
}
