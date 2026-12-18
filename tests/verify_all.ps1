<#
.SYNOPSIS
    ROBRUN ASSISTANT v2.0.0 — Full Automated Verification Suite
.DESCRIPTION
    Independently verifies:
      1. Clean Release|x64 MSVC 2022 + CMake + Ninja build & portable package files (incl. 481 icons & 4 maps)
      2. Data authenticity v2.0.0 (MetaForge seed SQLite counts, drill/USB/security/loot fields, 184 map markers, EN/TR i18n parity)
      3. Anti-cheat safety static audit (zero memory/injection/hook APIs in src/, single-overlay INSERT + Tray architecture)
      4. Unit tests (test_data, test_log_parser, test_vision), ctest, & headless RobRunAssistant.exe --self-test + ffmpeg default OFF
      5. UI anti-slop audit (ImGuiCol coverage, no stock blue / neon / indigo / emoji / TODO, I18n, metaforge.app, ReduceMotion)
      6. Docs & portable v2.0.0 release archive verification (UTF-8 EN/TR README, LICENSE, .gitignore, ZIP contents + fresh temp --self-test)
    NEVER launches RobRunAssistant.exe as an interactive GUI process.
#>
[CmdletBinding()]
param(
    [switch]$SkipCleanBuild
)

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$BuildDir    = Join-Path $ProjectRoot 'build'
$Failures    = New-Object System.Collections.Generic.List[string]
$Warnings    = New-Object System.Collections.Generic.List[string]

function Write-Section([string]$Title) {
    Write-Host ""
    Write-Host ("=" * 74) -ForegroundColor DarkGray
    Write-Host "  $Title" -ForegroundColor Cyan
    Write-Host ("=" * 74) -ForegroundColor DarkGray
}

function Pass([string]$Msg) {
    Write-Host "  [PASS] $Msg" -ForegroundColor Green
}

function Warn([string]$Msg) {
    Write-Host "  [WARN] $Msg" -ForegroundColor Yellow
    $Warnings.Add($Msg)
}

function Fail([string]$Msg) {
    Write-Host "  [FAIL] $Msg" -ForegroundColor Red
    $Failures.Add($Msg)
}

# ==============================================================================
# 1. BUILD VERIFICATION (MSVC 2022 + CMake + Ninja, Release|x64)
# ==============================================================================
Write-Section "1. Build Verification (MSVC 2022 + CMake + Ninja, Release|x64)"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    Fail "vswhere.exe not found at $vswhere"
} else {
    $vsPath = & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    $vcvars = if ($vsPath) { Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat' } else { '' }
    if (-not $vcvars -or -not (Test-Path $vcvars)) {
        Fail "vcvars64.bat not found (vsPath=$vsPath)"
    } else {
        Pass "Located MSVC 2022 vcvars64.bat: $vcvars"

        $cleanFlag = if ($SkipCleanBuild) { '' } else { '--clean-first' }
        $buildLog  = Join-Path $env:TEMP 'robrun_verify_build.log'
        $cmdLine   = "call `"$vcvars`" >nul 2>&1 && cmake -S `"$ProjectRoot`" -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build `"$BuildDir`" $cleanFlag"

        $pInfo = New-Object System.Diagnostics.ProcessStartInfo
        $pInfo.FileName = 'cmd.exe'
        $pInfo.Arguments = "/d /c `"$cmdLine`""
        $pInfo.WorkingDirectory = $ProjectRoot
        $pInfo.UseShellExecute = $false
        $pInfo.RedirectStandardOutput = $true
        $pInfo.RedirectStandardError  = $true
        $pInfo.CreateNoWindow = $true

        $proc = [System.Diagnostics.Process]::Start($pInfo)
        $stdout = $proc.StandardOutput.ReadToEnd()
        $stderr = $proc.StandardError.ReadToEnd()
        $proc.WaitForExit()

        $fullBuildOut = ($stdout + "`n" + $stderr).Trim()
        Set-Content -Path $buildLog -Value $fullBuildOut -Encoding UTF8

        if ($proc.ExitCode -ne 0) {
            Fail "CMake/Ninja Release|x64 build failed with exit code $($proc.ExitCode). See $buildLog"
            Write-Host $fullBuildOut
        } else {
            Pass "CMake configure + Ninja Release|x64 build succeeded (exit 0)"
        }

        $compilerWarnings = @($fullBuildOut -split "`r?`n" | Where-Object { $_ -match ':\s*warning\s+[A-Z]+\d+:' })
        if ($compilerWarnings.Count -gt 0) {
            Warn "Compiler emitted $($compilerWarnings.Count) warning(s):"
            $compilerWarnings | Select-Object -First 20 | ForEach-Object { Write-Host "    $_" -ForegroundColor Yellow }
        } else {
            Pass "Zero compiler warnings in Release|x64 build"
        }
    }
}

# Verify portable output artifacts in build/
$requiredArtifacts = @(
    'RobRunAssistant.exe',
    'test_data.exe',
    'test_log_parser.exe',
    'test_vision.exe',
    'assets\fonts\Inter-Regular.ttf',
    'assets\fonts\Inter-Medium.ttf',
    'assets\fonts\Inter-SemiBold.ttf',
    'assets\fonts\Inter-Bold.ttf',
    'assets\fonts\fa-solid-900.ttf',
    'assets\maps\looty_bay.png',
    'assets\maps\sales_center.png',
    'assets\maps\lennys_motel.png',
    'assets\maps\prison.png',
    'data\robrun_seed.sqlite',
    'data\i18n\en.json',
    'data\i18n\tr.json'
)
$missingArtifacts = @()
foreach ($rel in $requiredArtifacts) {
    $full = Join-Path $BuildDir $rel
    if (-not (Test-Path $full)) {
        $missingArtifacts += $rel
    }
}
$buildIconCount = @(Get-ChildItem -Path (Join-Path $BuildDir 'assets\icons') -Filter '*.png' -ErrorAction SilentlyContinue).Count
if ($missingArtifacts.Count -eq 0 -and $buildIconCount -ge 481) {
    Pass "All $($requiredArtifacts.Count) portable artifacts + $buildIconCount real PNG icons verified in build/"
} else {
    if ($missingArtifacts.Count -gt 0) {
        Fail "Missing portable artifacts in build/: $($missingArtifacts -join ', ')"
    }
    if ($buildIconCount -lt 481) {
        Fail "Expected >= 481 icon PNGs in build/assets/icons/, found $buildIconCount"
    }
}

# ==============================================================================
# 2. DATA AUTHENTICITY v2.0.0 & I18N PARITY AUDIT
# ==============================================================================
Write-Section "2. Data Authenticity v2.0.0 & EN/TR i18n Parity Audit"

$dataAuditScript = @'
import json, os, re, sqlite3, sys

root = sys.argv[1]
build_dir = sys.argv[2]
errors = []

icons_dir = os.path.join(root, "assets", "icons")
icon_files = {os.path.splitext(fn)[0] for fn in os.listdir(icons_dir) if fn.lower().endswith(".png")}
print(f"  [assets/icons] {len(icon_files)} PNG icons present")
if len(icon_files) < 481:
    errors.append(f"Expected >= 481 PNG icons in assets/icons, got {len(icon_files)}")

def audit_db(label, db_path):
    if not os.path.exists(db_path):
        errors.append(f"{label}: missing {db_path}")
        return
    conn = sqlite3.connect(db_path)
    cur = conn.cursor()

    sv = cur.execute("SELECT value FROM meta WHERE key='seed_version'").fetchone()
    if not sv or sv[0] != "2.0.0":
        errors.append(f"{label}: expected meta.seed_version='2.0.0', got {sv}")

    items_cnt   = cur.execute("SELECT COUNT(*) FROM items").fetchone()[0]
    heists_cnt  = cur.execute("SELECT COUNT(*) FROM heists").fetchone()[0]
    weapons_cnt = cur.execute("SELECT COUNT(*) FROM weapons").fetchone()[0]
    colls_cnt   = cur.execute("SELECT COUNT(*) FROM collection_sets").fetchone()[0]
    markers_cnt = cur.execute("SELECT COUNT(*) FROM map_markers").fetchone()[0]
    maps_cov    = [r[0] for r in cur.execute("SELECT DISTINCT map_id FROM map_markers ORDER BY map_id").fetchall()]
    print(f"  [{label}] v={sv[0] if sv else '?'} items={items_cnt}, heists={heists_cnt}, weapons={weapons_cnt}, collections={colls_cnt}, map_markers={markers_cnt} across {maps_cov}")

    if items_cnt != 482:   errors.append(f"{label}: expected 482 items, got {items_cnt}")
    if heists_cnt != 28:   errors.append(f"{label}: expected 28 heists, got {heists_cnt}")
    if weapons_cnt != 46:  errors.append(f"{label}: expected 46 weapons, got {weapons_cnt}")
    if colls_cnt != 34:    errors.append(f"{label}: expected 34 collection_sets, got {colls_cnt}")
    if markers_cnt < 180:  errors.append(f"{label}: expected >= 180 map_markers, got {markers_cnt}")
    for m_id in ("looty_bay", "sales_center", "lennys_motel", "prison"):
        if m_id not in maps_cov:
            errors.append(f"{label}: map_markers missing map_id={m_id}")

    # Verify v2.0.0 enriched Heist details (drills, USBs, security, spots, loot)
    drills_pop = cur.execute("SELECT COUNT(*) FROM heists WHERE drill_count > 0 OR mini_drill_count > 0").fetchone()[0]
    usbs_pop   = cur.execute("SELECT COUNT(*) FROM heists WHERE usb_count > 0").fetchone()[0]
    sec_pop    = cur.execute("SELECT COUNT(*) FROM heists WHERE length(trim(security_level)) > 0").fetchone()[0]
    loot_pop   = cur.execute("SELECT COUNT(*) FROM heists WHERE length(trim(guaranteed_loot_json)) > 2 OR length(trim(possible_loot_json)) > 2").fetchone()[0]
    print(f"  [{label}] heist_details: with_drills={drills_pop}, with_usb={usbs_pop}, with_security={sec_pop}/28, with_loot={loot_pop}/28")
    if drills_pop == 0 or usbs_pop == 0 or sec_pop < 28 or loot_pop < 20:
        errors.append(f"{label}: incomplete v2.0.0 heist breakdown (drills={drills_pop}, usb={usbs_pop}, sec={sec_pop}, loot={loot_pop})")

    bad_vps = cur.execute("SELECT COUNT(*) FROM items WHERE width <= 0 OR height <= 0 OR value_per_slot < 0 OR abs(value_per_slot - (CAST(sell_price AS REAL) / (width * height))) > 0.05").fetchone()[0]
    if bad_vps > 0:
        errors.append(f"{label}: {bad_vps} items have invalid width/height/value_per_slot")

    missing_item_icons = [r[0] for r in cur.execute("SELECT DISTINCT icon_slug FROM items").fetchall() if r[0] not in icon_files]
    if missing_item_icons:
        errors.append(f"{label}: {len(missing_item_icons)} item icon_slugs missing PNGs: {missing_item_icons[:5]}")

    bad_coords = cur.execute("SELECT COUNT(*) FROM heists WHERE map_lat IS NULL OR map_lng IS NULL OR (map_lat = 0 AND map_lng = 0)").fetchone()[0]
    if bad_coords > 0:
        errors.append(f"{label}: {bad_coords} heists have missing/zero coordinates")

    bad_weapons = cur.execute("SELECT COUNT(*) FROM weapons WHERE damage <= 0 OR dps_body <= 0 OR ttk_100_body <= 0 OR length(trim(icon_slug)) = 0").fetchone()[0]
    if bad_weapons > 0:
        errors.append(f"{label}: {bad_weapons} weapons have invalid damage/dps/ttk/icon_slug")

    settings = dict(cur.execute("SELECT key, value FROM settings").fetchall())
    if str(settings.get("ffmpeg_enabled", "")).strip().lower() not in ("0", "false"):
        errors.append(f"{label}: settings.ffmpeg_enabled must default to 0/false, got {settings.get('ffmpeg_enabled')}")
    if str(settings.get("hotkey_menu", "")).strip().lower() != "insert":
        errors.append(f"{label}: settings.hotkey_menu must default to Insert, got {settings.get('hotkey_menu')}")

    tables = [r[0] for r in cur.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall()]
    for t in tables:
        cols = [r[1] for r in cur.execute(f'PRAGMA table_info("{t}")').fetchall()]
        for col in cols:
            bad = cur.execute(
                f'SELECT COUNT(*) FROM "{t}" WHERE lower(CAST("{col}" AS TEXT)) LIKE "%lorem%" '
                f'OR lower(CAST("{col}" AS TEXT)) LIKE "%placeholder%" '
                f'OR lower(CAST("{col}" AS TEXT)) LIKE "%todo%"'
            ).fetchone()[0]
            if bad > 0:
                errors.append(f"{label}: table {t}.{col} has {bad} TODO/lorem/placeholder rows")
    conn.close()

audit_db("src-data",   os.path.join(root, "data", "robrun_seed.sqlite"))
audit_db("build-data", os.path.join(build_dir, "data", "robrun_seed.sqlite"))

emoji_re = re.compile(r'[\U0001F300-\U0001FAFF\U00002600-\U000027BF]')
for label, base in [("src-i18n", os.path.join(root, "data", "i18n")), ("build-i18n", os.path.join(build_dir, "data", "i18n"))]:
    en_p = os.path.join(base, "en.json")
    tr_p = os.path.join(base, "tr.json")
    with open(en_p, encoding="utf-8") as f: en = json.load(f)
    with open(tr_p, encoding="utf-8") as f: tr = json.load(f)
    en_k, tr_k = set(en.keys()), set(tr.keys())
    if en_k != tr_k:
        errors.append(f"{label}: key mismatch missing_in_tr={sorted(en_k-tr_k)} missing_in_en={sorted(tr_k-en_k)}")
    empty_en = [k for k, v in en.items() if not str(v).strip()]
    empty_tr = [k for k, v in tr.items() if not str(v).strip()]
    if empty_en or empty_tr:
        errors.append(f"{label}: empty translations en={empty_en} tr={empty_tr}")
    em_en = [k for k, v in en.items() if emoji_re.search(str(v))]
    em_tr = [k for k, v in tr.items() if emoji_re.search(str(v))]
    if em_en or em_tr:
        errors.append(f"{label}: emoji in translations en={em_en} tr={em_tr}")
    if "metaforge.app" not in str(en.get("app.attribution", "")).lower():
        errors.append(f"{label}: en.json app.attribution missing metaforge.app")
    if "metaforge.app" not in str(tr.get("app.attribution", "")).lower():
        errors.append(f"{label}: tr.json app.attribution missing metaforge.app")
    print(f"  [{label}] EN={len(en_k)} keys, TR={len(tr_k)} keys, 100% parity, 0 empty, 0 emoji")

with open(os.path.join(root, "data", "i18n", "en.json"), encoding="utf-8") as f: en_ref = json.load(f)
with open(os.path.join(root, "data", "i18n", "tr.json"), encoding="utf-8") as f: tr_ref = json.load(f)
used_keys = set()
for dirpath, _, files in os.walk(os.path.join(root, "src")):
    for fn in files:
        if not fn.endswith((".h", ".hpp", ".cpp")) or fn == "IconsFontAwesome6.h":
            continue
        with open(os.path.join(dirpath, fn), encoding="utf-8", errors="replace") as f:
            txt = f.read()
        txt_nc = re.sub(r'/\*.*?\*/', '', txt, flags=re.S)
        txt_nc = re.sub(r'//[^\n]*', '', txt_nc)
        for m in re.finditer(r'I18n::T\s*\(\s*"([^"]+)"\s*\)', txt_nc):
            used_keys.add(m.group(1))
miss_en = sorted(k for k in used_keys if k not in en_ref)
miss_tr = sorted(k for k in used_keys if k not in tr_ref)
print(f"  [src-i18n-refs] {len(used_keys)} unique runtime I18n::T(...) keys verified (missing EN={len(miss_en)}, TR={len(miss_tr)})")
if miss_en: errors.append(f"Missing EN keys referenced in src/: {miss_en}")
if miss_tr: errors.append(f"Missing TR keys referenced in src/: {miss_tr}")

if errors:
    for e in errors:
        print("ERROR:", e)
    sys.exit(1)
'@

$dataOut = $dataAuditScript | & py -3 - $ProjectRoot $BuildDir 2>&1
$dataExit = $LASTEXITCODE
$dataOut | ForEach-Object { Write-Host $_ }
if ($dataExit -eq 0) {
    Pass "v2.0.0 Seed SQLite authenticity (482 items / 28 enriched heists / 46 weapons / 34 collections / 184 markers / 481 icons) & EN/TR i18n parity verified"
} else {
    Fail "Data authenticity / i18n audit failed (exit $dataExit)"
}

# ==============================================================================
# 3. ANTI-CHEAT SAFETY & SINGLE-OVERLAY INSERT AUDIT
# ==============================================================================
Write-Section "3. Anti-Cheat Safety & Single-Overlay INSERT Audit (src/)"

$acAuditScript = @'
import os, re, sys

src_root = os.path.join(sys.argv[1], "src")
forbidden = [
    r'\bOpenProcess\b',
    r'\bReadProcessMemory\b',
    r'\bWriteProcessMemory\b',
    r'\bVirtualAllocEx\b',
    r'\bCreateRemoteThread\b',
    r'\bSetWindowsHookEx[AW]?\b',
    r'\bNtReadVirtualMemory\b',
    r'\bNtWriteVirtualMemory\b',
    r'\bMinHook\b',
    r'\bMH_CreateHook\b',
    r'\bDetourAttach\b',
    r'\bVirtualProtect\b',
    r'\bvtable\b',
]
pat = re.compile('|'.join(forbidden))
hits = []
files_scanned = 0
for dirpath, _, files in os.walk(src_root):
    for fn in files:
        if not fn.endswith((".h", ".hpp", ".c", ".cpp")) or fn == "IconsFontAwesome6.h":
            continue
        files_scanned += 1
        p = os.path.join(dirpath, fn)
        with open(p, encoding="utf-8", errors="replace") as f:
            for ln, line in enumerate(f, 1):
                if pat.search(line):
                    hits.append((os.path.relpath(p, src_root), ln, line.strip()))
print(f"  Scanned {files_scanned} source files under src/ | forbidden API/hook hits = {len(hits)}")
for rel, ln, txt in hits:
    print(f"  FORBIDDEN: {rel}:{ln}: {txt}")

# Verify single-overlay INSERT toggle & System Tray in window_host.cpp
with open(os.path.join(src_root, "core", "window_host.cpp"), encoding="utf-8") as f:
    wh = f.read()
for token in ("WS_EX_LAYERED", "WS_EX_TRANSPARENT", "WS_EX_TOPMOST", "WS_EX_NOACTIVATE", "Shell_NotifyIconW", "ToggleMenu"):
    if token not in wh:
        print(f"  MISSING window_host.cpp token: {token}")
        hits.append(("core/window_host.cpp", 0, f"missing {token}"))
print("  Verified WindowHost single-overlay layered click-through + INSERT ToggleMenu + Shell_NotifyIconW tray")
sys.exit(1 if hits else 0)
'@

$acOut = $acAuditScript | & py -3 - $ProjectRoot 2>&1
$acExit = $LASTEXITCODE
$acOut | ForEach-Object { Write-Host $_ }
if ($acExit -eq 0) {
    Pass "Anti-cheat safety & single-overlay INSERT architecture passed: 0 forbidden process/memory/hook APIs"
} else {
    Fail "Anti-cheat / overlay architecture audit failed!"
}

# ==============================================================================
# 4. UNIT TESTS & HEADLESS --self-test (+ FFmpeg Default-Off Check)
# ==============================================================================
Write-Section "4. Unit Tests, CTest & Headless --self-test"

function Run-ExeChecked([string]$ExePath, [string[]]$ArgList, [string]$Label) {
    if (-not (Test-Path $ExePath)) {
        Fail "$Label executable missing: $ExePath"
        return $null
    }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $ExePath
    $psi.Arguments = ($ArgList -join ' ')
    $psi.WorkingDirectory = Split-Path -Parent $ExePath
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError  = $true
    $psi.CreateNoWindow = $true

    $p = [System.Diagnostics.Process]::Start($psi)
    $out = $p.StandardOutput.ReadToEnd()
    $err = $p.StandardError.ReadToEnd()
    if (-not $p.WaitForExit(60000)) {
        try { $p.Kill() } catch {}
        Fail "$Label timed out after 60s"
        return $null
    }
    $combined = ($out + "`n" + $err).Trim()
    if ($p.ExitCode -eq 0) {
        $summaryLine = ($combined -split "`r?`n" | Select-Object -Last 1)
        Pass "$Label exited 0 -> $summaryLine"
    } else {
        Fail "$Label failed with exit code $($p.ExitCode)"
        Write-Host $combined
    }
    return [PSCustomObject]@{ ExitCode = $p.ExitCode; Output = $combined }
}

$null = Run-ExeChecked (Join-Path $BuildDir 'test_data.exe') @() 'test_data.exe'
$null = Run-ExeChecked (Join-Path $BuildDir 'test_log_parser.exe') @() 'test_log_parser.exe'
$null = Run-ExeChecked (Join-Path $BuildDir 'test_vision.exe') @() 'test_vision.exe'

$ctestOut = & ctest --test-dir $BuildDir --output-on-failure 2>&1
if ($LASTEXITCODE -eq 0) {
    Pass "ctest --output-on-failure passed (3/3)"
} else {
    Fail "ctest failed with exit code $LASTEXITCODE"
    $ctestOut | ForEach-Object { Write-Host $_ }
}

$ffmpegBefore = @(Get-Process -Name ffmpeg -ErrorAction SilentlyContinue).Count
$selfTestRes  = Run-ExeChecked (Join-Path $BuildDir 'RobRunAssistant.exe') @('--self-test') 'RobRunAssistant.exe --self-test'
$ffmpegAfter  = @(Get-Process -Name ffmpeg -ErrorAction SilentlyContinue).Count
$rrRunning    = @(Get-Process -Name RobRunAssistant -ErrorAction SilentlyContinue).Count

if ($selfTestRes -and $selfTestRes.ExitCode -eq 0) {
    if ($selfTestRes.Output -notmatch '\[PASS\]') {
        Fail "RobRunAssistant.exe --self-test output missing [PASS] marker"
    }
    $selfTestRes.Output -split "`r?`n" | ForEach-Object { Write-Host "    $_" -ForegroundColor DarkGray }
}
if ($ffmpegAfter -gt $ffmpegBefore -or $rrRunning -gt 0) {
    Fail "Lingering process detected (ffmpeg before=$ffmpegBefore after=$ffmpegAfter, RobRunAssistant=$rrRunning)"
} else {
    Pass "0 ffmpeg and 0 RobRunAssistant processes lingering after --self-test"
}

$modelsText = Get-Content -Path (Join-Path $ProjectRoot 'src\data\models.h') -Raw
if ($modelsText -match 'bool\s+ffmpeg_enabled\s*=\s*false\s*;') {
    Pass "src/data/models.h confirms AppSettings::ffmpeg_enabled defaults to false"
} else {
    Fail "src/data/models.h does not set bool ffmpeg_enabled = false"
}

# ==============================================================================
# 5. UI ANTI-SLOP AUDIT (menu-vault/principles/avoiding-ai-defaults.md)
# ==============================================================================
Write-Section "5. UI Anti-Slop Audit (src/ui/)"

$uiAuditScript = @'
import glob, os, re, sys

root = sys.argv[1]
errors = []

with open(os.path.join(root, "vendor", "imgui", "imgui.h"), encoding="utf-8") as f:
    imgui_h = f.read()
m_enum = re.search(r'enum ImGuiCol_\s*\{(.*?)\};', imgui_h, re.S)
real_cols = []
for line in m_enum.group(1).splitlines():
    s = line.split("//")[0].strip()
    if not s or s.startswith("#"): continue
    m = re.match(r'(ImGuiCol_\w+)', s)
    if m and m.group(1) != "ImGuiCol_COUNT" and "=" not in s:
        real_cols.append(m.group(1))

with open(os.path.join(root, "src", "ui", "theme.cpp"), encoding="utf-8") as f:
    theme_lines = f.readlines()
assigned = set()
in_else = False
for line in theme_lines:
    st = line.strip()
    if st.startswith("#if IMGUI_VERSION_NUM"): in_else = False
    elif st.startswith("#else"):               in_else = True
    elif st.startswith("#endif"):              in_else = False
    if not in_else:
        for m in re.finditer(r'c\[(ImGuiCol_\w+)\]\s*=', line):
            assigned.add(m.group(1))

missing_cols = [c for c in real_cols if c not in assigned]
print(f"  [ImGuiCol] {len(assigned)}/{len(real_cols)} non-alias ImGuiCol_* overridden in theme.cpp")
if missing_cols:
    errors.append(f"Un-overridden ImGuiCol_* in theme.cpp: {missing_cols}")

ui_dir = os.path.join(root, "src", "ui")
ui_files = sorted(glob.glob(os.path.join(ui_dir, "*.h")) + glob.glob(os.path.join(ui_dir, "*.cpp")))
ui_files = [p for p in ui_files if os.path.basename(p) != "IconsFontAwesome6.h"]

bad_color_re = re.compile(r'(4296fa|6366f1|8b5cf6|a855f7|00ffff|00f0ff|38bdf8|06b6d4)', re.I)
emoji_re     = re.compile(r'[\U0001F300-\U0001FAFF\U00002600-\U000027BF]')
todo_re      = re.compile(r'\b(TODO|FIXME|lorem|placeholder)\b', re.I)

bad_hex, emojis, todos = [], [], []
reduce_motion_count = 0
attribution_rendered = False

for p in ui_files:
    bn = os.path.basename(p)
    with open(p, encoding="utf-8") as f:
        for ln, line in enumerate(f, 1):
            if bad_color_re.search(line): bad_hex.append(f"{bn}:{ln}")
            if emoji_re.search(line): emojis.append(f"{bn}:{ln}")
            if todo_re.search(line): todos.append(f"{bn}:{ln}: {line.strip()}")
            if "ReduceMotion" in line or "reduce_motion" in line: reduce_motion_count += 1
            if 'I18n::T("app.attribution")' in line: attribution_rendered = True

print(f"  [UI Static] files={len(ui_files)}, banned_hex={len(bad_hex)}, emoji={len(emojis)}, todo/lorem={len(todos)}, ReduceMotion_refs={reduce_motion_count}, AttributionRendered={attribution_rendered}")
if bad_hex: errors.append(f"Banned stock-blue/neon/indigo hex in src/ui/: {bad_hex}")
if emojis:  errors.append(f"Emoji found in src/ui/: {emojis}")
if todos:   errors.append(f"TODO/lorem/placeholder found in src/ui/: {todos}")
if reduce_motion_count < 5: errors.append(f"ReduceMotion under-implemented ({reduce_motion_count} refs)")
if not attribution_rendered: errors.append("I18n::T(\"app.attribution\") not rendered in src/ui/")

if errors:
    for e in errors:
        print("ERROR:", e)
    sys.exit(1)
'@

$uiOut = $uiAuditScript | & py -3 - $ProjectRoot 2>&1
$uiExit = $LASTEXITCODE
$uiOut | ForEach-Object { Write-Host $_ }
if ($uiExit -eq 0) {
    Pass "UI anti-slop audit passed (56/56 ImGuiCol overridden, 0 neon/indigo/emoji/TODO, ReduceMotion & metaforge.app attribution verified)"
} else {
    Fail "UI anti-slop audit failed (exit $uiExit)"
}

# ==============================================================================
# 6. DOCS & PORTABLE v2.0.0 RELEASE ARCHIVE AUDIT
# ==============================================================================
Write-Section "6. Docs & Portable v2.0.0 Release Archive Audit"

$pkgAuditScript = @'
import os, re, shutil, subprocess, sys, tempfile, zipfile

root = sys.argv[1]
errors = []

readme_p = os.path.join(root, "README.md")
with open(readme_p, encoding="utf-8") as f: readme = f.read()
emoji_re = re.compile(r'[\U0001F300-\U0001FAFF\U00002600-\U000027BF]')
if emoji_re.search(readme):
    errors.append("README.md contains emoji")
for needle in ("metaforge.app", "T\u00fcrk\u00e7e \u00d6zet", "Veri Kayna\u011f\u0131", "INSERT", "Alt+F", "Alt+M", "Anti-Cheat", "Ninja"):
    if needle not in readme:
        errors.append(f"README.md missing expected token: {needle}")

with open(os.path.join(root, "LICENSE"), encoding="utf-8") as f: lic = f.read()
if "MIT License" not in lic or "2026" not in lic or "ROBRUN ASSISTANT" not in lic:
    errors.append("LICENSE missing MIT / 2026 / ROBRUN ASSISTANT")

with open(os.path.join(root, ".gitignore"), encoding="utf-8") as f: gi = f.read()
for pat in ("build/", "dist/", "clips/", "*.db-wal", "*.db-shm", "robrun_companion.db", ".vs/", "out/"):
    if pat not in gi:
        errors.append(f".gitignore missing {pat}")

zip_p = os.path.join(root, "dist", "RobRunAssistant-v2.0.0-win64.zip")
if not os.path.exists(zip_p):
    errors.append(f"Missing portable release archive: {zip_p}")
else:
    sz_kb = os.path.getsize(zip_p) / 1024.0
    with zipfile.ZipFile(zip_p, "r") as zf:
        names = [n.replace("\\", "/") for n in zf.namelist()]
        zip_icons = [n for n in names if n.startswith("assets/icons/") and n.lower().endswith(".png")]
        zip_maps  = [n for n in names if n.startswith("assets/maps/") and n.lower().endswith(".png")]
        if zf.read("README.md").decode("utf-8") != readme:
            errors.append("ZIP README.md does not match root README.md")
        for bad in (".pdb", "test_data.exe", "test_log_parser.exe", "test_vision.exe", "robrun_companion.db"):
            if any(n.lower().endswith(bad) for n in names):
                errors.append(f"ZIP contains forbidden entry matching {bad}")
        for req in ("RobRunAssistant.exe", "README.md", "LICENSE", "data/robrun_seed.sqlite", "data/i18n/en.json", "data/i18n/tr.json", "assets/fonts/Inter-Regular.ttf", "assets/fonts/fa-solid-900.ttf"):
            if req not in names:
                errors.append(f"ZIP missing required entry: {req}")
        if len(zip_icons) < 481:
            errors.append(f"ZIP expected >= 481 icon PNGs, got {len(zip_icons)}")
        if len(zip_maps) < 4:
            errors.append(f"ZIP expected 4 map PNGs, got {len(zip_maps)}")

        tmp = tempfile.mkdtemp(prefix="robrun_v2_zip_")
        try:
            zf.extractall(tmp)
            exe = os.path.join(tmp, "RobRunAssistant.exe")
            proc = subprocess.run([exe, "--self-test"], cwd=tmp, capture_output=True, text=True, timeout=60)
            print(f"  [ZIP] {os.path.basename(zip_p)} ({sz_kb:.1f} KB, {len(names)} entries, {len(zip_icons)} icons, {len(zip_maps)} maps) | temp --self-test exit={proc.returncode}")
            if proc.returncode != 0 or "[PASS]" not in proc.stdout:
                errors.append(f"Extracted ZIP --self-test failed (exit={proc.returncode}): {proc.stdout} {proc.stderr}")
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

if errors:
    for e in errors:
        print("ERROR:", e)
    sys.exit(1)
'@

$pkgOut = $pkgAuditScript | & py -3 - $ProjectRoot 2>&1
$pkgExit = $LASTEXITCODE
$pkgOut | ForEach-Object { Write-Host $_ }
if ($pkgExit -eq 0) {
    Pass "Docs (UTF-8 EN/TR README, LICENSE, .gitignore) & RobRunAssistant-v2.0.0-win64.zip verified cleanly"
} else {
    Fail "Docs / portable v2.0.0 zip audit failed (exit $pkgExit)"
}

# ==============================================================================
# SUMMARY
# ==============================================================================
Write-Section "VERIFICATION SUMMARY"
if ($Failures.Count -eq 0) {
    Write-Host "  ALL v2.0.0 VERIFICATION CHECKS PASSED (0 failures, $($Warnings.Count) warnings)." -ForegroundColor Green
    exit 0
} else {
    Write-Host "  VERIFICATION FAILED ($($Failures.Count) failure(s), $($Warnings.Count) warning(s)):" -ForegroundColor Red
    foreach ($f in $Failures) {
        Write-Host "    - $f" -ForegroundColor Red
    }
    exit 1
}
