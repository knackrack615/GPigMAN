# SPDX-License-Identifier: AGPL-3.0-or-later
# GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
# Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
# Post-build checks (CI and local): run after build.cmd. Exit code 0 = everything passed.
#  1. out\ has the release layout; the vendored OpenXR headers match their reviewed SHA-256 (openxr\sha256.tsv).
#  2. d3d9.dll exports Direct3DCreate9 and imports only USER32 + KERNEL32 (anything else is loaded at run time).
#  3. The MCP bridge answers an MCP handshake on 127.0.0.1, running against its built-in fake game (--selftest):
#     initialize, notifications/initialized, tools/list, and a wrong token gets 401. Uses a throwaway token and its own
#     port, so it never touches a real game or an installed bridge.
# Works in Windows PowerShell 5.1 and PowerShell 7.
param(
    [string]$Root = '',
    [int]$Port = 18765
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 leaves $PSScriptRoot empty in parameter defaults, so the default is set here.
if (-not $Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
$ProgressPreference = 'SilentlyContinue'
$out = Join-Path $Root 'out'

# 1. layout
foreach ($f in 'd3d9.dll', 'gforce_fix.ini', 'gpigmcp\gpigmcp.exe', 'gpigmcp\gpigmcp.exe.config', 'gpigmcp\gpigmcp.ini',
               'GPigMAN-licenses\LICENSE.txt', 'GPigMAN-licenses\NOTICE.txt', 'GPigMAN-licenses\imgui-LICENSE.txt',
               'GPigMAN-licenses\openxr-LICENSE.txt') {
    if (-not (Test-Path (Join-Path $out $f))) { throw "missing out\$f (run build.cmd first)" }
}
Write-Host "layout: ok"

# 1b. vendored OpenXR headers are byte-identical to the reviewed release (tools/d3d9proxy/openxr/sha256.tsv)
$xr = Join-Path $Root 'tools\d3d9proxy\openxr'
foreach ($line in Get-Content (Join-Path $xr 'sha256.tsv')) {
    if (-not $line.Trim()) { continue }
    $name, $want = $line -split "`t"
    $got = (Get-FileHash -Algorithm SHA256 (Join-Path $xr $name)).Hash.ToLowerInvariant()
    if ($got -ne $want) { throw "openxr\${name}: SHA-256 $got, expected $want" }
}
Write-Host "openxr headers: ok"

# 2. d3d9.dll exports / imports
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$dumpbin = & $vswhere -latest -products * -find 'VC\Tools\MSVC\**\dumpbin.exe' | Select-Object -First 1
if (-not $dumpbin) { throw 'dumpbin.exe not found (Visual Studio C++ tools)' }
$dll = Join-Path $out 'd3d9.dll'
$exp = & $dumpbin /nologo /exports $dll
if ($LASTEXITCODE -ne 0) { throw "dumpbin /exports failed ($LASTEXITCODE)" }
$names = @($exp | ForEach-Object { if ($_ -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]{8}\s+(\S+)') { $Matches[1] } })
if ($names -notcontains 'Direct3DCreate9') { throw 'd3d9.dll does not export Direct3DCreate9' }
$imp = & $dumpbin /nologo /imports $dll
if ($LASTEXITCODE -ne 0) { throw "dumpbin /imports failed ($LASTEXITCODE)" }
$dlls = @($imp | ForEach-Object { if ($_ -match '^\s{4}(\S+\.dll)$') { $Matches[1].ToUpperInvariant() } })
$extra = @($dlls | Where-Object { $_ -ne 'USER32.DLL' -and $_ -ne 'KERNEL32.DLL' })
if ($extra.Count -gt 0) { throw ("d3d9.dll imports more than USER32 + KERNEL32: " + ($extra -join ', ')) }
Write-Host ("d3d9.dll: {0} exports, imports {1}: ok" -f $names.Count, ($dlls -join ' + '))

# 3. bridge handshake (--selftest)
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('gpigmcp-check-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
$proc = $null
try {
    Copy-Item (Join-Path $out 'gpigmcp\*') $tmp
    $bytes = New-Object byte[] 32
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    $token = [Convert]::ToBase64String($bytes).TrimEnd('=').Replace('+', '-').Replace('/', '_')
    $tokenFile = Join-Path $tmp 'mcp.token'
    [IO.File]::WriteAllText($tokenFile, $token, [Text.Encoding]::ASCII)
    $ini = Join-Path $tmp 'gpigmcp.ini'
    $lines = Get-Content $ini | ForEach-Object {
        if ($_ -match '^Port=') { "Port=$Port" }
        elseif ($_ -match '^TokenFile=') { "TokenFile=$tokenFile" }
        elseif ($_ -match '^(Bind|AllowRemote)=') { $Matches[1] + '=127.0.0.1' }
        else { $_ }
    }
    Set-Content -Path $ini -Value $lines -Encoding ASCII
    $proc = Start-Process (Join-Path $tmp 'gpigmcp.exe') -ArgumentList '--selftest', '--config', "`"$ini`"" -PassThru -NoNewWindow `
        -RedirectStandardOutput (Join-Path $tmp 'stdout.txt') -RedirectStandardError (Join-Path $tmp 'stderr.txt')

    $url = "http://127.0.0.1:$Port/mcp"
    $headers = @{ Authorization = "Bearer $token"; Accept = 'application/json, text/event-stream' }
    $init = '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"gpigman-ci","version":"1"}}}'
    $resp = $null
    $deadline = (Get-Date).AddSeconds(20)
    while (-not $resp) {
        if ($proc.HasExited) { throw ("bridge exited early: " + (Get-Content (Join-Path $tmp 'stdout.txt') -Raw)) }
        try { $resp = Invoke-WebRequest -UseBasicParsing -Uri $url -Method Post -Headers $headers -ContentType 'application/json' -Body $init }
        catch { if ((Get-Date) -gt $deadline) { throw "no answer from the bridge on ${url}: $($_.Exception.Message)" }; Start-Sleep -Milliseconds 500 }
    }
    if ([int]$resp.StatusCode -ne 200) { throw "initialize: HTTP $($resp.StatusCode)" }
    $session = @($resp.Headers['Mcp-Session-Id'])[0]
    if (-not $session) { throw 'initialize: no Mcp-Session-Id header' }
    $server = ($resp.Content | ConvertFrom-Json).result.serverInfo
    Write-Host ("initialize: 200, server {0} {1}" -f $server.name, $server.version)

    $headers['Mcp-Session-Id'] = [string]$session
    $headers['MCP-Protocol-Version'] = '2025-06-18'
    $r = Invoke-WebRequest -UseBasicParsing -Uri $url -Method Post -Headers $headers -ContentType 'application/json' -Body '{"jsonrpc":"2.0","method":"notifications/initialized"}'
    if ([int]$r.StatusCode -ne 202) { throw "notifications/initialized: HTTP $($r.StatusCode)" }
    $r = Invoke-WebRequest -UseBasicParsing -Uri $url -Method Post -Headers $headers -ContentType 'application/json' -Body '{"jsonrpc":"2.0","id":2,"method":"tools/list"}'
    $tools = @(($r.Content | ConvertFrom-Json).result.tools)
    if ($tools.Count -lt 1) { throw 'tools/list: no tools' }
    Write-Host ("tools/list: {0} tools" -f $tools.Count)

    $code = 0
    try {
        $bad = @{ Authorization = 'Bearer not-the-token-00000000000000000000000000000'; Accept = 'application/json, text/event-stream' }
        $r = Invoke-WebRequest -UseBasicParsing -Uri $url -Method Post -Headers $bad -ContentType 'application/json' -Body $init
        $code = [int]$r.StatusCode
    }
    catch { $code = [int]$_.Exception.Response.StatusCode }
    if ($code -ne 401) { throw "wrong token: expected 401, got $code" }
    Write-Host "wrong token: 401"
    Write-Host "all checks passed"
}
finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force; $proc.WaitForExit(5000) | Out-Null }
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
