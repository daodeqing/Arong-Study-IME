[CmdletBinding()]
param(
    [string]$TargetVersion = '0.0.1',
    [string]$RepoRoot = (Split-Path -Parent $PSScriptRoot),
    # Component paths are relative to RepoRoot and default to the consolidated layout.
    # Historical or custom layouts remain available through explicit overrides.
    [string]$TsfDirectory = 'windows',
    [string]$ServerDirectory = 'server',
    [string]$DictionaryDirectory = 'MetasequoiaImeDict',
    # 词格打分用的语言模型不随词库发布下发，而是由 scripts/build-language-model.ps1
    # 从钉住的上游语料现场转换到这个目录。
    [string]$LanguageModelDirectory = 'language-model',
    # THIRD_PARTY_NOTICES.txt used to sit next to the tip's sources. In the consolidated repository
    # the notice covers the whole product and lives at the root, one level above windows/, so where
    # to read it is no longer answered by where the tip is.
    [string]$NoticesDirectory = '.',
    [switch]$Light,
    # PDBs are ~140 MB against ~20 MB of actual binaries, and Inno Setup compresses them with solid
    # LZMA2, so staging them is what makes a local packaging run take minutes. Symbols are therefore
    # opt-in: the release job and test-symbols.ps1 pass this, everyday local runs do not. The
    # assertions above still require the build to have produced matching PDBs either way.
    [switch]$IncludeSymbols
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Assert-PathExists {
    param([Parameter(Mandatory)][string]$LiteralPath, [Parameter(Mandatory)][string]$Description)
    if (-not (Test-Path -LiteralPath $LiteralPath)) {
        throw "$Description 不存在：$LiteralPath"
    }
}

function Copy-DirectoryContents {
    param([Parameter(Mandatory)][string]$Source, [Parameter(Mandatory)][string]$Destination)
    Assert-PathExists -LiteralPath $Source -Description '源目录'
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    Get-ChildItem -LiteralPath $Source -Force | Copy-Item -Destination $Destination -Recurse -Force
}

function Reset-Directory {
    param([Parameter(Mandatory)][string]$LiteralPath)
    if (Test-Path -LiteralPath $LiteralPath) {
        Remove-Item -LiteralPath $LiteralPath -Recurse -Force
    }
    New-Item -ItemType Directory -Path $LiteralPath -Force | Out-Null
}

$serverRelease = Join-Path $RepoRoot (Join-Path $ServerDirectory 'build-release\bin\Release')
$dictionaryReplayRelease = Join-Path $serverRelease 'ArongStudyImeDictionaryReplay.exe'
$tsf32Release = Join-Path $RepoRoot (Join-Path $TsfDirectory 'build32-release\Release\ArongStudyImeTsf.dll')
$tsf64Release = Join-Path $RepoRoot (Join-Path $TsfDirectory 'build64-release\Release\ArongStudyImeTsf.dll')
$tsf32Pdb = Join-Path $RepoRoot (Join-Path $TsfDirectory 'build32-release\Release\ArongStudyImeTsf.pdb')
$tsf64Pdb = Join-Path $RepoRoot (Join-Path $TsfDirectory 'build64-release\Release\ArongStudyImeTsf.pdb')
# 原生（Direct2D）设置窗口用到的图标与图片，按原相对路径装到数据目录的 assets\settings\。
$settingsAssets = Join-Path $RepoRoot (Join-Path $ServerDirectory 'assets\settings')
$defaultSkinsSource = Join-Path $RepoRoot 'skins\default'
$serverConfig = Join-Path $RepoRoot (Join-Path $ServerDirectory 'assets\config\config.toml')
$factoryConfig = Join-Path $PSScriptRoot 'default_config\config.default.toml'
$pinyinTable = Join-Path $RepoRoot (Join-Path $ServerDirectory 'assets\tables\pinyin.txt')
$appIcon = Join-Path $RepoRoot (Join-Path $ServerDirectory 'src\resource\MetasequoiaIME.ico')
# 输入法语言配置的图标，与 TSF DLL 里的 IDIS_METASEQUOIAIME 是同一个文件。安装器把它放到固定路径，
# DLL 注册时优先用它，免得图标路径随版本目录变化（见 msime_setup.iss）。
$tipIcon = Join-Path $RepoRoot (Join-Path $TsfDirectory 'image\msime.ico')
$thirdPartyNotices = Join-Path $RepoRoot (Join-Path $NoticesDirectory 'THIRD_PARTY_NOTICES.txt')
$license = Join-Path $RepoRoot 'LICENSE'
$dictionaryDb = Join-Path $RepoRoot (Join-Path $DictionaryDirectory 'out\msime.db')
$dictionaryManifest = Join-Path $RepoRoot (Join-Path $DictionaryDirectory 'out\dictionary-manifest.json')
$englishDb = Join-Path $RepoRoot (Join-Path $DictionaryDirectory 'out\english.db')
$languageModel = Join-Path $RepoRoot (Join-Path $LanguageModelDirectory 'sc.lm')
$languageModelNotice = Join-Path $RepoRoot (Join-Path $LanguageModelDirectory 'NOTICE.md')

Assert-PathExists -LiteralPath $RepoRoot -Description '源码仓库根目录'
Assert-PathExists -LiteralPath $serverRelease -Description 'Server Release 输出目录'
Assert-PathExists -LiteralPath $dictionaryReplayRelease -Description '用户词库回放程序 Release EXE'
Assert-PathExists -LiteralPath $tsf32Release -Description '32 位 TSF Release DLL'
Assert-PathExists -LiteralPath $tsf64Release -Description '64 位 TSF Release DLL'
Assert-PathExists -LiteralPath $tsf32Pdb -Description '32 位 TSF Release PDB'
Assert-PathExists -LiteralPath $tsf64Pdb -Description '64 位 TSF Release PDB'
$serverExecutables = @(
    Get-ChildItem -LiteralPath $serverRelease -Recurse -File -Filter '*.exe' |
        Where-Object { $_.BaseName -notlike '*Tests' -and $_.BaseName -notlike 'test_*' }
)
$missingServerPdb = @(
    $serverExecutables |
        Where-Object {
            -not (Test-Path -LiteralPath (Join-Path $_.DirectoryName "$($_.BaseName).pdb"))
        } |
        ForEach-Object { Join-Path $_.DirectoryName "$($_.BaseName).pdb" }
)
if ($missingServerPdb.Count -gt 0) {
    throw "Server Release 缺少同名 PDB：$($missingServerPdb -join ', ')"
}
Assert-PathExists -LiteralPath $serverConfig -Description 'Server config.toml'
Assert-PathExists -LiteralPath $appIcon -Description '应用图标'
Assert-PathExists -LiteralPath $tipIcon -Description '输入法语言配置图标 msime.ico'
Assert-PathExists -LiteralPath $thirdPartyNotices -Description '第三方声明 THIRD_PARTY_NOTICES.txt'
Assert-PathExists -LiteralPath $license -Description '许可证 LICENSE'
Assert-PathExists -LiteralPath $settingsAssets -Description '设置窗口图片资源目录'
Assert-PathExists -LiteralPath $defaultSkinsSource -Description '内置皮肤设置清单 skins\default'

if (-not $Light) {
    Assert-PathExists -LiteralPath $factoryConfig -Description '出厂配置 default_config\config.default.toml'
    Assert-PathExists -LiteralPath $pinyinTable -Description '完整拼音音节表 pinyin.txt'
    Assert-PathExists -LiteralPath $dictionaryDb -Description '词库数据库 msime.db'
    Assert-PathExists -LiteralPath $englishDb -Description '英文词库数据库 english.db'
    python -c @"
import sqlite3, sys
cols = list(sqlite3.connect(sys.argv[1]).execute('PRAGMA table_info(english_words)'))
names = {row[1] for row in cols}
pk = [row[1] for row in cols if row[5] > 0]
if 'weight' not in names or pk != ['word', 'display']:
    raise SystemExit('english.db schema is stale; rebuild with weight and PRIMARY KEY(word, display)')
"@ $englishDb
    if ($LASTEXITCODE -ne 0) {
        throw "英文词库数据库 schema 检查失败：$englishDb"
    }
    # 摘要校验留在 build-language-model.ps1 里：它既有 lock.json 又刚生成完文件。
    # 这里只确认文件在，与 msime.db 一样 —— 词库的摘要也是由 product_lock.py 校验的。
    Assert-PathExists -LiteralPath $languageModel `
        -Description '词格整句语言模型 sc.lm（用 scripts\build-language-model.ps1 生成）'
    Assert-PathExists -LiteralPath $languageModelNotice -Description 'libime 语言模型授权声明 NOTICE.md'
}

$targetAppData = Join-Path $PSScriptRoot 'app_data'
$targetServer = Join-Path $PSScriptRoot 'server_exe'
$targetTsf = Join-Path $PSScriptRoot 'tsf_dll'

if ($Light) {
    Write-Host '轻量模式：跳过词库、拼音表和出厂配置，只刷新 TSF、Server 和设置窗口图片资源。'
    New-Item -ItemType Directory -Path $targetAppData -Force | Out-Null
}
else {
    Reset-Directory -LiteralPath $targetAppData
    if (-not (Get-Content -LiteralPath $pinyinTable | Where-Object { $_.Trim() -eq 'xing' })) {
        throw "完整拼音音节表缺少 xing：$pinyinTable"
    }
    Copy-Item -LiteralPath $pinyinTable -Destination (Join-Path $targetAppData 'pinyin.txt') -Force
    Copy-Item -LiteralPath $dictionaryDb -Destination (Join-Path $targetAppData 'msime.db') -Force
    if (Test-Path -LiteralPath $dictionaryManifest) {
        Copy-Item -LiteralPath $dictionaryManifest -Destination (Join-Path $targetAppData 'dictionary-manifest.json') -Force
    }
    Copy-Item -LiteralPath $englishDb -Destination (Join-Path $targetAppData 'english.db') -Force
    # sc.lm 落在资源目录根下，与 msime.db 同级：engine/contracts/assets 的清单就是这么
    # 声明这个资源的路径的，引擎按该清单里的文件名去找。
    Copy-Item -LiteralPath $languageModel -Destination (Join-Path $targetAppData 'sc.lm') -Force
    # 模型数据是 LGPL-2.1-or-later 的第三方作品，声明必须跟着二进制到用户磁盘上，
    # 理由同下面 rime-ice 那段。
    Copy-Item -LiteralPath $languageModelNotice -Destination (Join-Path $targetAppData 'libime-lm-NOTICE.md') -Force

    $defaultConfigPath = Join-Path $targetAppData 'config.default.toml'
    # 出厂配置来自本仓库的 default_config，不依赖本机是否已安装输入法。
    # 安装脚本用 onlyifdoesntexist 生成用户 config.toml，升级不会覆盖已有方案/主题。
    Copy-Item -LiteralPath $factoryConfig -Destination $defaultConfigPath -Force
    $defaultConfig = Get-Content -LiteralPath $defaultConfigPath -Raw
    if ($defaultConfig -notmatch '(?m)^schema\s*=\s*"quanpin"\s*$') {
        throw '出厂配置的 input.schema 必须是 quanpin。'
    }
    if ($defaultConfig -notmatch '(?m)^theme_mode\s*=\s*"system"\s*$') {
        throw '出厂配置的 appearance.theme_mode 必须是 system。'
    }
    if ($defaultConfig -match '(?m)^diagnostic_log\s*=\s*true\s*$') {
        throw '出厂配置不应默认打开 diagnostic_log。'
    }
    if ($defaultConfig -notmatch '(?m)^settings_window_linger\s*=\s*"off"\s*$') {
        throw '出厂配置的 appearance.settings_window_linger 必须是 off（关闭后立即退出）。'
    }
    foreach ($sentenceSwitch in @('sentence_wordlattice')) {
        if ($defaultConfig -notmatch "(?m)^$sentenceSwitch\s*=\s*true\s*$") {
            throw "出厂配置的 association.$sentenceSwitch 必须默认开启。"
        }
    }
    $defaultConfig = $defaultConfig.TrimEnd("`r", "`n") + "`r`n"
    Set-Content -LiteralPath $defaultConfigPath -Value $defaultConfig -Encoding utf8NoBOM -NoNewline
    foreach ($stagedUserConfig in @('config.toml', 'config.base.toml')) {
        $stagedPath = Join-Path $targetAppData $stagedUserConfig
        if (Test-Path -LiteralPath $stagedPath) {
            Remove-Item -LiteralPath $stagedPath -Force
        }
    }
}

# 轻量模式不清空 app_data，旧版本留下的 html\（WebView2 页面）要在这里删掉，免得被打进包里。
$legacyHtml = Join-Path $targetAppData 'html'
if (Test-Path -LiteralPath $legacyHtml) {
    Remove-Item -LiteralPath $legacyHtml -Recurse -Force
}
$targetAssets = Join-Path $targetAppData 'assets'
$targetSettingsAssets = Join-Path $targetAssets 'settings'
if (Test-Path -LiteralPath $targetAssets) {
    Remove-Item -LiteralPath $targetAssets -Recurse -Force
}
Copy-DirectoryContents -Source $settingsAssets -Destination $targetSettingsAssets
$vocabularyAssets = Join-Path $RepoRoot (Join-Path $ServerDirectory 'assets\vocabulary')
if (Test-Path -LiteralPath $vocabularyAssets) {
    $targetVocabularyAssets = Join-Path $targetAssets 'vocabulary'
    New-Item -ItemType Directory -Path $targetVocabularyAssets -Force | Out-Null
    $cetJson = Join-Path $vocabularyAssets 'cet.json'
    if (Test-Path -LiteralPath $cetJson) {
        $cetBuilder = Join-Path $RepoRoot 'omarchy\scripts\build_cet_bin.py'
        Assert-PathExists -LiteralPath $cetBuilder -Description 'CET 二进制词表编译脚本 build_cet_bin.py'
        python $cetBuilder --input $cetJson --output (Join-Path $targetVocabularyAssets 'cet.bin')
        if ($LASTEXITCODE -ne 0) {
            throw "编译 cet.bin 失败：$cetJson"
        }
    }
    $ecdictLicense = Join-Path $vocabularyAssets 'ECDICT-LICENSE.txt'
    if (Test-Path -LiteralPath $ecdictLicense) {
        Copy-Item -LiteralPath $ecdictLicense -Destination (Join-Path $targetVocabularyAssets 'ECDICT-LICENSE.txt') -Force
    }
}

# 内置皮肤的出厂清单（开关与完整外观，含 canvas 基底）。安装脚本每次都整份覆盖到数据目录的
# skins\default，用户在那里的改动升级后不保留。
# 不放进 app_data：app_data 的顶层条目都在卸载时按 IsShippedAppDataItem 删除，而 skins
# 整个目录归用户（外部皮肤也在里面），不能进那份名单。
$targetDefaultSkins = Join-Path $PSScriptRoot 'default_skins'
Reset-Directory -LiteralPath $targetDefaultSkins
Copy-DirectoryContents -Source $defaultSkinsSource -Destination $targetDefaultSkins

# Server Release 输出整体复制，但测试程序及其 PDB 绝不能进入安装包。
# 带 -IncludeSymbols 时其他 PDB 保留在对应 EXE 旁边，方便安装后直接进行崩溃分析。
Reset-Directory -LiteralPath $targetServer
Copy-DirectoryContents -Source $serverRelease -Destination $targetServer
Get-ChildItem -LiteralPath $targetServer -Recurse -File -Filter '*Tests.exe' |
    Remove-Item -Force
Get-ChildItem -LiteralPath $targetServer -Recurse -File -Filter 'test_*.exe' |
    Remove-Item -Force
if ($IncludeSymbols) {
    Get-ChildItem -LiteralPath $targetServer -Recurse -File -Filter '*Tests.pdb' |
        Remove-Item -Force
    Get-ChildItem -LiteralPath $targetServer -Recurse -File -Filter 'test_*.pdb' |
        Remove-Item -Force
}
else {
    Get-ChildItem -LiteralPath $targetServer -Recurse -File -Filter '*.pdb' |
        Remove-Item -Force
}

Reset-Directory -LiteralPath $targetTsf
$targetTsf32 = Join-Path $targetTsf '32'
$targetTsf64 = Join-Path $targetTsf '64'
New-Item -ItemType Directory -Path $targetTsf32, $targetTsf64 -Force | Out-Null
Copy-Item -LiteralPath $tsf32Release -Destination $targetTsf32 -Force
Copy-Item -LiteralPath $tsf64Release -Destination $targetTsf64 -Force
if ($IncludeSymbols) {
    Copy-Item -LiteralPath $tsf32Pdb -Destination $targetTsf32 -Force
    Copy-Item -LiteralPath $tsf64Pdb -Destination $targetTsf64 -Force
}
Copy-Item -LiteralPath $appIcon -Destination (Join-Path $PSScriptRoot 'ArongStudyIme.ico') -Force
Copy-Item -LiteralPath $tipIcon -Destination (Join-Path $PSScriptRoot 'ArongStudyImeTip.ico') -Force
# rime-ice is GPL-3.0 and requires attribution, and its content forms the bulk of msime.db, so the
# notice has to reach the user's disk rather than only exist in the source repository.
Copy-Item -LiteralPath $thirdPartyNotices -Destination (Join-Path $PSScriptRoot 'THIRD_PARTY_NOTICES.txt') -Force
# GPLv3 sections 4 and 6 require a copy of the licence to reach whoever receives the program, and the
# packaged product includes third-party GPL-3.0 dictionary data. macOS and Linux already install the
# licence text (CMakeLists.txt in MSIME-Apple and MSIME-Linux); Windows is the platform that actually
# ships at volume and was the only one omitting it. THIRD_PARTY_NOTICES.txt does not cover this: it
# points at "the LICENSE file" without carrying the GPL text itself.
Copy-Item -LiteralPath $license -Destination (Join-Path $PSScriptRoot 'LICENSE.txt') -Force

$targetIss = Join-Path $PSScriptRoot 'msime_setup.iss'
Assert-PathExists -LiteralPath $targetIss -Description '安装脚本'
$issContent = Get-Content -LiteralPath $targetIss -Raw
if ($issContent -notmatch '(?m)^#define\s+MyAppVersion\s+"[^"]+"\s*$') {
    throw '未能在安装脚本中找到 MyAppVersion。'
}
$updatedIss = [regex]::Replace(
    $issContent,
    '(?m)^#define\s+MyAppVersion\s+"[^"]+"\s*$',
    "#define MyAppVersion   `"$TargetVersion`""
)
# .gitattributes pins this repo to eol=lf; emit LF so packaging does not leave the file as a
# CRLF-only diff that git flags as modified while `git diff` shows no textual change.
$updatedIss = $updatedIss.TrimEnd("`r", "`n") + "`n"
Set-Content -LiteralPath $targetIss -Value $updatedIss -Encoding utf8NoBOM -NoNewline

$serverBinaryCount = @(Get-ChildItem -LiteralPath $targetServer -Recurse -File -Include '*.exe', '*.dll').Count
$tsfBinaryCount = @(Get-ChildItem -LiteralPath $targetTsf -Recurse -File -Include '*.exe', '*.dll').Count
$symbolCount = @(
    Get-ChildItem -LiteralPath $targetServer, $targetTsf -Recurse -File -Filter '*.pdb'
).Count
$modeLabel = if ($Light) { '轻量' } else { '完整' }
if (-not $IncludeSymbols) { $modeLabel += '，不含符号' }
Write-Host "安装文件准备完成（$modeLabel）：$PSScriptRoot"
Write-Host "版本：$TargetVersion；Server EXE/DLL：$serverBinaryCount 个；TSF EXE/DLL：$tsfBinaryCount 个；PDB：$symbolCount 个。"
