$ErrorActionPreference = 'Continue'
$PSNativeCommandUseErrorActionPreference = $false
Set-Location 'D:\dev\OpenSysprepTool'

# 离线 hive 三项的实测验收：我的文档 / 收藏夹 / IE 主页。
#
# 为什么必须拷一份 NTUSER.DAT 来测：这三项写的是
# <系统盘>\Users\Default\NTUSER.DAT，直接改等于改了本机所有新用户的默认配置。
# 所以这里把真实的默认配置复制到临时目录，用 optimization.defaultUserHive
# 指过去，验证「挂载 -> 写 -> 卸载 -> 重新挂载读回」整条链路，绝不碰原件。
#
# 需要管理员：RegLoadKey 要求启用 SeRestorePrivilege / SeBackupPrivilege。

$ospt = if ($args.Count -ge 1) { $args[0] } else { 'build\bin\Release\ospt.exe' }

# 提权进程的输出没法用 Start-Process 重定向（-Verb RunAs 与 -RedirectStandardOutput 互斥），
# 所以自己开一份 transcript 落盘，便于事后核对。
$transcript = Join-Path (Get-Location) 'build\m10\hive-verify.log'
New-Item -ItemType Directory -Path (Split-Path $transcript) -Force | Out-Null
try { Start-Transcript -Path $transcript -Force | Out-Null } catch { }
$work = Join-Path (Get-Location) 'build\m10\hive-check'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Path $work | Out-Null

$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { Write-Host "  PASS  $name" }
    else {
        Write-Host "  FAIL  $name  [$detail]"
        $script:fail++
    }
}

$elevated = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $elevated) {
    Write-Host '  SKIP  离线 hive 往返  [当前会话未提权；RegLoadKey 需要管理员]'
    Write-Host 'RESULT: ALL PASSED（0 项检查，1 项跳过）'
    try { Stop-Transcript | Out-Null } catch { }
    exit 0
}

$source = 'C:\Users\Default\NTUSER.DAT'
if (-not (Test-Path -LiteralPath $source)) {
    Write-Host "  SKIP  离线 hive 往返  [本机没有 $source]"
    Write-Host 'RESULT: ALL PASSED（0 项检查，1 项跳过）'
    try { Stop-Transcript | Out-Null } catch { }
    exit 0
}

$copy = Join-Path $work 'ntuser.dat'
Copy-Item -LiteralPath $source -Destination $copy -Force
Check '拷出一份默认用户配置用于测试' (Test-Path -LiteralPath $copy)

$cfg = Join-Path $work 'cfg.json'
$json = @"
{
  "schemaVersion": 1,
  "optimization": {
    "moveDocuments": true, "documentsSmart": false, "myDocumentsTarget": "D:\\OspDocs",
    "moveFavorites": true, "favoritesSmart": false, "favoritesTarget": "D:\\OspFavs",
    "saveIeHomePage": true, "ieHomePage": "http://osp.example/home",
    "defaultUserHive": "$($copy -replace '\\','\\')"
  },
  "runPlan": []
}
"@
Set-Content -LiteralPath $cfg -Value $json -Encoding UTF8

$journal = Join-Path $work 'journal.json'

# 机器默认那两个值会真的写进本机 HKLM（那正是要验的落点），
# 所以先拍下来，跑完原样写回 —— 验收脚本不许把测试网址留在测试机上。
$hklmKey = 'HKLM\SOFTWARE\Microsoft\Internet Explorer\Main'
function ReadHklmValue([string]$name) {
    # 不要用 reg.exe 的输出做字符串切分：值名里有空格（"Start Page"），
    # 按空白切出来的第 4 段会是 "REG_SZ    http://..."。直接用注册表提供程序取值。
    $item = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Internet Explorer\Main' `
        -Name $name -ErrorAction SilentlyContinue
    if ($null -eq $item) { return $null }
    return $item.$name
}
$beforeStart = ReadHklmValue 'Start Page'
$beforeDefault = ReadHklmValue 'Default_Page_URL'

$output = & $ospt --prepare $cfg --execute --journal $journal *>&1 | ForEach-Object { [string]$_ }
$code = $LASTEXITCODE
$output | ForEach-Object { Write-Host "    $_" }

Check 'prepare --execute 退出码 0' ($code -eq 0) "exit=$code"
# 判定用 ASCII 标记：ospt 输出是 UTF-8，PowerShell 用 ANSI 解码后中文会成乱码，
# 拿中文去匹配必然匹配不上（实测踩过），所以只看动作名与值名。
$ieWarning = ($output | Select-String -Pattern 'warning:\s*optimization\.saveIeHomePage').Count -gt 0
$ieHive = ($output | Select-String -Pattern 'HiveSet.*Start Page').Count -gt 0
$ieMachine = ($output | Select-String -Pattern 'saveIeHomePage\.machine').Count -gt 0
$ieDefault = ($output | Select-String -Pattern 'saveIeHomePage\.defaultPageUrl').Count -gt 0
Check 'IE 主页：默认用户 hive 真的写了（不是降级告警）' ($ieHive -and -not $ieWarning) `
      "warning=$ieWarning hive=$ieHive"
Check 'IE 主页：机器默认两个值都写了' ($ieMachine -and $ieDefault) `
      "machine=$ieMachine defaultPageUrl=$ieDefault"

# 机器默认的落地证据：直接读 HKLM（离屏 hive 与它无关）
$nowStart = ReadHklmValue 'Start Page'
$nowDefault = ReadHklmValue 'Default_Page_URL'
Check 'HKLM Start Page = 配置里的网址' ($nowStart -eq 'http://osp.example/home') "实际=$nowStart"
Check 'HKLM Default_Page_URL = 配置里的网址' ($nowDefault -eq 'http://osp.example/home') "实际=$nowDefault"

# 还原本机（原来没有这个值就删掉，别留一个测试网址）
if ($null -eq $beforeStart) {
    & reg.exe delete $hklmKey /v 'Start Page' /f 2>&1 | Out-Null
} else {
    & reg.exe add $hklmKey /v 'Start Page' /t REG_SZ /d $beforeStart /f 2>&1 | Out-Null
}
if ($null -eq $beforeDefault) {
    & reg.exe delete $hklmKey /v 'Default_Page_URL' /f 2>&1 | Out-Null
} else {
    & reg.exe add $hklmKey /v 'Default_Page_URL' /t REG_SZ /d $beforeDefault /f 2>&1 | Out-Null
}
Check '本机 HKLM 已还原' ((ReadHklmValue 'Start Page') -eq $beforeStart) `
      ("现在=" + (ReadHklmValue 'Start Page') + " 原来=$beforeStart")

# 重新挂载副本，读回两个路径值 —— 这才证明「卸载后真的落盘」
& reg.exe unload 'HKU\OSPTCHECK' 2>&1 | Out-Null
$loadMsg = & reg.exe load 'HKU\OSPTCHECK' $copy 2>&1
$loadOk = $LASTEXITCODE -eq 0
Check '执行完能重新挂载副本（说明卸载干净）' $loadOk ("load exit=$LASTEXITCODE msg=$loadMsg")

if ($loadOk) {
    $folders = & reg.exe query 'HKU\OSPTCHECK\Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders' 2>&1
    $personal = ($folders | Select-String -Pattern 'Personal\s+REG_\w+\s+(.+)$').Matches
    $favorites = ($folders | Select-String -Pattern 'Favorites\s+REG_\w+\s+(.+)$').Matches
    $personalValue = if ($personal.Count -gt 0) { $personal[0].Groups[1].Value.Trim() } else { '' }
    $favoritesValue = if ($favorites.Count -gt 0) { $favorites[0].Groups[1].Value.Trim() } else { '' }
    Check "我的文档已写入副本 (Personal = D:\OspDocs)" ($personalValue -eq 'D:\OspDocs') "实际=$personalValue"
    Check "收藏夹已写入副本 (Favorites = D:\OspFavs)" ($favoritesValue -eq 'D:\OspFavs') "实际=$favoritesValue"
    Check '路径值是 REG_EXPAND_SZ' (($folders | Select-String -Pattern 'REG_EXPAND_SZ').Count -ge 2)

    # IE 主页：卸载后重新挂载读回 —— 只信读回来的值，不信「写入成功」这句话
    $ieMain = & reg.exe query 'HKU\OSPTCHECK\Software\Microsoft\Internet Explorer\Main' /v 'Start Page' 2>&1
    $ieLine = $ieMain | Select-String -Pattern 'Start Page\s+REG_SZ\s+(\S+)$'
    $ieValue = if ($ieLine) { $ieLine.Matches[0].Groups[1].Value } else { '' }
    Check 'IE 主页已写入副本并被读回' ($ieValue -eq 'http://osp.example/home') "实际=$ieValue"

    & reg.exe unload 'HKU\OSPTCHECK' 2>&1 | Out-Null
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue

Write-Host ''
if ($fail -gt 0) {
    Write-Host "RESULT: FAILED（$fail 项失败）"
    try { Stop-Transcript | Out-Null } catch { }
    exit 1
}
Write-Host 'RESULT: ALL PASSED'
try { Stop-Transcript | Out-Null } catch { }
exit 0
