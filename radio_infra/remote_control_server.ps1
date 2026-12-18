<#
.SYNOPSIS
    Micro-servidor HTTP local (127.0.0.1:8088) para la App Android / PWA de Control Remoto
    de Radio Patiperro. Protegido con PIN en %APPDATA%\DiscNativePro\remote_pin.txt.
    Expuesto de forma segura por HTTPS mediante Cloudflare Tunnel (https://control.tudominio.com).
#>
param(
    [int]$Port = 8088
)

$ErrorActionPreference = "Continue"
$appData   = Join-Path $env:APPDATA "DiscNativePro"
$pinFile   = Join-Path $appData "remote_pin.txt"
$stateFile = Join-Path $appData "ai_radio_state.json"
$chatFile  = Join-Path $appData "chat_history.json"
$cmdFile        = Join-Path $appData "ai_radio_commands.json"
$catalogFile    = Join-Path $appData "library_catalog.json"
$personalPlFile = Join-Path $appData "personal_playlists.json"
$sharedPlFile   = Join-Path $appData "shared_playlists.json"
$usersFile      = Join-Path $appData "personal_users.json"
$statsFile      = Join-Path $appData "play_stats.json"
$htmlFile       = Join-Path $PSScriptRoot "remote_app.html"

function Get-SharedPlaylists {
    if (!(Test-Path $sharedPlFile)) { return @() }
    try {
        $raw = [System.IO.File]::ReadAllText($sharedPlFile, [System.Text.Encoding]::UTF8)
        if ([string]::IsNullOrWhiteSpace($raw)) { return @() }
        $parsed = $raw | ConvertFrom-Json
        if ($null -eq $parsed) { return @() }
        return @($parsed)
    } catch { return @() }
}

function Save-SharedPlaylists($arr) {
    if (!(Test-Path $appData)) { New-Item -ItemType Directory -Path $appData -Force | Out-Null }
    $json = ConvertTo-Json -InputObject @($arr) -Depth 6 -Compress
    [System.IO.File]::WriteAllText($sharedPlFile, $json, [System.Text.Encoding]::UTF8)
}

function Get-PersonalUsers {
    if (!(Test-Path $usersFile)) { return @() }
    try {
        $raw = [System.IO.File]::ReadAllText($usersFile, [System.Text.Encoding]::UTF8)
        if ([string]::IsNullOrWhiteSpace($raw)) { return @() }
        $parsed = $raw | ConvertFrom-Json
        if ($null -eq $parsed) { return @() }
        return @($parsed)
    } catch { return @() }
}

function Save-PersonalUsers($arr) {
    if (!(Test-Path $appData)) { New-Item -ItemType Directory -Path $appData -Force | Out-Null }
    $json = ConvertTo-Json -InputObject @($arr) -Depth 4 -Compress
    [System.IO.File]::WriteAllText($usersFile, $json, [System.Text.Encoding]::UTF8)
}

function Resolve-PinSession([string]$pin) {
    if ([string]::IsNullOrWhiteSpace($pin)) { return $null }
    if (-not [string]::IsNullOrEmpty($expectedPin) -and $pin -eq $expectedPin) {
        return @{ role = "admin"; id = "admin"; name = "Administrador" }
    }
    foreach ($u in (Get-PersonalUsers)) {
        if ($u.pin -and $u.pin -eq $pin) {
            return @{ role = "personal"; id = [string]$u.id; name = [string]$u.name }
        }
    }
    return $null
}

function Get-UserPlaylistsFile([string]$userId) {
    if ($userId -eq "admin" -or [string]::IsNullOrWhiteSpace($userId)) {
        return $personalPlFile
    }
    $safeId = $userId -replace '[^a-zA-Z0-9_\-]',''
    return (Join-Path $appData "personal_playlists_$safeId.json")
}

Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.Json;

public class RadioLibraryIndex {
    public class TrackRow {
        public int i { get; set; }
        public string t { get; set; }
        public string a { get; set; }
        public string f { get; set; }
        public int d { get; set; }
        public string p { get; set; }
        public int plays { get; set; }
    }
    public class SearchResponse {
        public bool ok { get; set; }
        public int total { get; set; }
        public int matched { get; set; }
        public int offset { get; set; }
        public TrackRow[] items { get; set; }
    }

    private static TrackRow[] _rows = Array.Empty<TrackRow>();
    private static string[] _hays = Array.Empty<string>();
    private static DateTime _mtime = DateTime.MinValue;
    private static DateTime _lastDlScan = DateTime.MinValue;
    private static string _lastDlRoot = "";

    private static string Fold(string s) {
        if (string.IsNullOrEmpty(s)) return "";
        return s.ToLowerInvariant()
            .Replace('á', 'a').Replace('é', 'e').Replace('í', 'i')
            .Replace('ó', 'o').Replace('ú', 'u').Replace('ñ', 'n').Replace('ü', 'u');
    }

    public static void EnsureLoaded(string path) {
        EnsureLoadedWithExtras(path, _lastDlRoot);
    }

    public static void EnsureLoadedWithExtras(string path, string dlRoot) {
        if (!string.IsNullOrEmpty(dlRoot)) _lastDlRoot = dlRoot;
        bool needReload = false;
        if (File.Exists(path)) {
            var fi = new FileInfo(path);
            if (fi.LastWriteTimeUtc != _mtime || _rows.Length == 0) needReload = true;
        }
        bool needDlScan = (!string.IsNullOrEmpty(_lastDlRoot) && Directory.Exists(_lastDlRoot) && (DateTime.UtcNow - _lastDlScan).TotalSeconds >= 2.0);

        if (needReload && File.Exists(path)) {
            var fi = new FileInfo(path);
            var raw = File.ReadAllText(path, Encoding.UTF8);
            var parsed = JsonSerializer.Deserialize<TrackRow[]>(raw);
            if (parsed != null) {
                var hays = new string[parsed.Length];
                for (int k = 0; k < parsed.Length; k++) {
                    var r = parsed[k];
                    hays[k] = Fold((r.t ?? "") + " " + (r.a ?? "") + " " + (r.f ?? ""));
                }
                _rows = parsed;
                _hays = hays;
                _mtime = fi.LastWriteTimeUtc;
                needDlScan = !string.IsNullOrEmpty(_lastDlRoot) && Directory.Exists(_lastDlRoot);
            }
        }

        // Merge any brand-new MP3/M4A files in RadioPatiperro that aren't in library_catalog.json yet!
        if (needDlScan) {
            _lastDlScan = DateTime.UtcNow;
            try {
                var diskFiles = Directory.GetFiles(_lastDlRoot, "*.*", SearchOption.AllDirectories);
                int added = 0;
                var extraRows = new TrackRow[64];
                var extraHays = new string[64];
                for (int di = 0; di < diskFiles.Length; di++) {
                    string fp = diskFiles[di];
                    string ext = Path.GetExtension(fp).ToLowerInvariant();
                    if (ext != ".mp3" && ext != ".m4a") continue;
                    bool exists = false;
                    for (int k = 0; k < _rows.Length; k++) {
                        if (string.Equals(_rows[k].p, fp, StringComparison.OrdinalIgnoreCase)) { exists = true; break; }
                    }
                    if (!exists) {
                        if (added >= extraRows.Length) {
                            Array.Resize(ref extraRows, extraRows.Length * 2);
                            Array.Resize(ref extraHays, extraHays.Length * 2);
                        }
                        string fn = Path.GetFileNameWithoutExtension(fp);
                        string parent = Path.GetFileName(Path.GetDirectoryName(fp) ?? "") ?? "Descargas";
                        string art = parent;
                        string tit = fn;
                        int dash = fn.IndexOf(" - ");
                        if (dash > 0) { art = fn.Substring(0, dash).Trim(); tit = fn.Substring(dash + 3).Trim(); }
                        var nr = new TrackRow { i = _rows.Length + added, t = tit, a = art, f = parent, d = 0, p = fp, plays = 0 };
                        extraRows[added] = nr;
                        extraHays[added] = Fold(tit + " " + art + " " + parent);
                        added++;
                    }
                }
                if (added > 0) {
                    int oldLen = _rows.Length;
                    Array.Resize(ref _rows, oldLen + added);
                    Array.Resize(ref _hays, oldLen + added);
                    for (int m = 0; m < added; m++) {
                        _rows[oldLen + m] = extraRows[m];
                        _hays[oldLen + m] = extraHays[m];
                    }
                }
            } catch {}
        }
    }

    public static void SetPlayCounts(string[] paths, int[] counts) {
        if (paths == null || counts == null || _rows == null) return;
        int n = Math.Min(paths.Length, counts.Length);
        for (int k = 0; k < _rows.Length; k++) {
            int c = 0;
            string rp = _rows[k].p;
            if (!string.IsNullOrEmpty(rp)) {
                for (int j = 0; j < n; j++) {
                    if (string.Equals(rp, paths[j], StringComparison.OrdinalIgnoreCase)) { c = counts[j]; break; }
                }
            }
            _rows[k].plays = c;
        }
    }

    public static string SearchJson(string catalogPath, string dlRoot, string query, int offset, int limit) {
        EnsureLoadedWithExtras(catalogPath, dlRoot);
        var rows = _rows;
        var hays = _hays;
        int total = rows.Length;
        if (offset < 0) offset = 0;
        if (limit < 1 || limit > 100) limit = 50;

        string q = Fold(query ?? "").Trim();
        var hotIdx = new int[256];
        int hotCnt = 0;
        int matched = 0;

        // Pass 1: find all matching hot tracks (plays > 5) so they ALWAYS sort first by play count!
        var terms = q.Length > 0 ? q.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries) : Array.Empty<string>();
        for (int k = 0; k < total; k++) {
            bool ok = true;
            if (terms.Length > 0) {
                string hay = hays[k];
                for (int ti = 0; ti < terms.Length; ti++) {
                    if (hay.IndexOf(terms[ti], StringComparison.Ordinal) < 0) { ok = false; break; }
                }
            }
            if (!ok) continue;
            matched++;
            if (rows[k].plays > 5) {
                if (hotCnt >= hotIdx.Length) Array.Resize(ref hotIdx, hotIdx.Length * 2);
                hotIdx[hotCnt++] = k;
            }
        }

        // Sort hot tracks descending by plays
        for (int a = 0; a < hotCnt - 1; a++) {
            for (int b = a + 1; b < hotCnt; b++) {
                if (rows[hotIdx[b]].plays > rows[hotIdx[a]].plays) {
                    int tmp = hotIdx[a]; hotIdx[a] = hotIdx[b]; hotIdx[b] = tmp;
                }
            }
        }

        var items = new TrackRow[limit];
        int itemCount = 0;
        int pos = 0;

        // Add hot tracks (>5 plays) first
        for (int h = 0; h < hotCnt && itemCount < limit; h++) {
            if (pos >= offset) items[itemCount++] = rows[hotIdx[h]];
            pos++;
        }

        // Fill remaining page with normal tracks (<=5 plays)
        if (itemCount < limit) {
            for (int k = 0; k < total && itemCount < limit; k++) {
                if (rows[k].plays > 5) continue;
                bool ok = true;
                if (terms.Length > 0) {
                    string hay = hays[k];
                    for (int ti = 0; ti < terms.Length; ti++) {
                        if (hay.IndexOf(terms[ti], StringComparison.Ordinal) < 0) { ok = false; break; }
                    }
                }
                if (!ok) continue;
                if (pos >= offset) items[itemCount++] = rows[k];
                pos++;
            }
        }

        Array.Resize(ref items, itemCount);
        var respObj = new SearchResponse { ok = true, total = total, matched = matched, offset = offset, items = items };
        return JsonSerializer.Serialize(respObj);
    }

    public static string GetPathByIndex(string catalogPath, int idx) {
        EnsureLoaded(catalogPath);
        if (idx < 0 || idx >= _rows.Length) return "";
        return _rows[idx].p ?? "";
    }

    public static TrackRow FindLocalMatch(string catalogPath, string title, string artist) {
        EnsureLoaded(catalogPath);
        string tFold = Fold(title ?? "").Trim();
        // Strip parenthetical tags & punctuation
        int pIdx = tFold.IndexOf('('); if (pIdx > 2) tFold = tFold.Substring(0, pIdx).Trim();
        int bIdx = tFold.IndexOf('['); if (bIdx > 2) tFold = tFold.Substring(0, bIdx).Trim();
        var tSb = new StringBuilder();
        foreach (char c in tFold) if (char.IsLetterOrDigit(c)) tSb.Append(c);
        string tKey = tSb.ToString();
        if (tKey.Length < 4) return null;

        string aFold = Fold(artist ?? "").Trim();
        var aSb = new StringBuilder();
        foreach (char c in aFold) if (char.IsLetterOrDigit(c)) aSb.Append(c);
        string aKey = aSb.ToString();

        var rows = _rows;
        var hays = _hays;
        for (int k = 0; k < rows.Length; k++) {
            string rt = Fold(rows[k].t ?? "");
            var rSb = new StringBuilder();
            foreach (char c in rt) if (char.IsLetterOrDigit(c)) rSb.Append(c);
            string rKey = rSb.ToString();
            if (rKey.Length < 4) continue;
            bool titleMatch = (rKey == tKey) || (tKey.Length >= 7 && rKey.Contains(tKey)) || (rKey.Length >= 7 && tKey.Contains(rKey));
            if (!titleMatch) continue;
            if (tKey.Length >= 8 || aKey.Length < 3 || hays[k].Replace(" ", "").Contains(aKey)) {
                return rows[k];
            }
        }
        return null;
    }

    public static bool IsAllowedPath(string catalogPath, string candidatePath) {
        if (string.IsNullOrEmpty(candidatePath)) return false;
        EnsureLoaded(catalogPath);
        for (int k = 0; k < _rows.Length; k++) {
            if (string.Equals(_rows[k].p, candidatePath, StringComparison.OrdinalIgnoreCase)) return true;
        }
        return false;
    }
}
"@ -ReferencedAssemblies @(
    [System.Text.Json.JsonSerializer].Assembly.Location,
    [System.Collections.Generic.List[string]].Assembly.Location,
    [System.IO.File].Assembly.Location,
    [System.Runtime.GCSettings].Assembly.Location
)
$manFile   = Join-Path $PSScriptRoot "manifest.json"
$swFile    = Join-Path $PSScriptRoot "sw.js"
$icon192   = Join-Path $PSScriptRoot "icon-192.png"
$icon512   = Join-Path $PSScriptRoot "icon-512.png"

$expectedPin = if (Test-Path $pinFile) { (Get-Content $pinFile -Raw).Trim() } else { "" }

$listener = New-Object System.Net.HttpListener
$listener.Prefixes.Add("http://127.0.0.1:$Port/")
$listener.Start()
Write-Host "[Radio Patiperro Remote] Escuchando en http://127.0.0.1:$Port/ (PIN activo)" -ForegroundColor Green

function Send-Bytes($resp, [byte[]]$bytes, [string]$contentType, [int]$statusCode = 200) {
    $resp.StatusCode = $statusCode
    $resp.ContentType = $contentType
    $resp.Headers.Add("Cache-Control", "no-store")
    $resp.ContentLength64 = $bytes.Length
    $resp.OutputStream.Write($bytes, 0, $bytes.Length)
    $resp.OutputStream.Close()
}

function Send-Text($resp, [string]$text, [string]$contentType, [int]$statusCode = 200) {
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($text)
    Send-Bytes $resp $bytes "$contentType; charset=utf-8" $statusCode
}

while ($listener.IsListening) {
    try {
        $ctx  = $listener.GetContext()
        $req  = $ctx.Request
        $resp = $ctx.Response
        $path = $req.Url.AbsolutePath

        if ($path -eq "/" -or $path -eq "/index.html") {
            $html = [System.IO.File]::ReadAllText($htmlFile, [System.Text.Encoding]::UTF8)
            Send-Text $resp $html "text/html" 200
            continue
        }

        if ($path -eq "/manifest.json") {
            $man = [System.IO.File]::ReadAllText($manFile, [System.Text.Encoding]::UTF8)
            Send-Text $resp $man "application/manifest+json" 200
            continue
        }

        if ($path -eq "/sw.js") {
            $sw = [System.IO.File]::ReadAllText($swFile, [System.Text.Encoding]::UTF8)
            Send-Text $resp $sw "application/javascript" 200
            continue
        }

        if ($path -eq "/icon-192.png" -and (Test-Path $icon192)) {
            $b = [System.IO.File]::ReadAllBytes($icon192)
            Send-Bytes $resp $b "image/png" 200
            continue
        }

        if ($path -eq "/icon-512.png" -and (Test-Path $icon512)) {
            $b = [System.IO.File]::ReadAllBytes($icon512)
            Send-Bytes $resp $b "image/png" 200
            continue
        }

        # All /api/* endpoints require valid X-Radio-Pin (admin PIN or personal user PIN)
        $providedPin = $req.Headers["X-Radio-Pin"]
        if ([string]::IsNullOrEmpty($providedPin) -and $path -eq "/api/preview") {
            $providedPin = $req.QueryString["pin"]
        }
        $session = Resolve-PinSession $providedPin
        if ($null -eq $session) {
            Send-Text $resp '{"ok":false,"error":"PIN incorrecto"}' "application/json" 401
            continue
        }

        if ($path -eq "/api/auth_info" -and $req.HttpMethod -eq "GET") {
            $out = @{
                ok   = $true
                role = $session.role
                id   = $session.id
                name = $session.name
            } | ConvertTo-Json -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/users") {
            if ($session.role -ne "admin") {
                Send-Text $resp '{"ok":false,"error":"Solo administrador"}' "application/json" 403
                continue
            }
            if ($req.HttpMethod -eq "GET") {
                $users = @(Get-PersonalUsers | ForEach-Object {
                    $plf = Get-UserPlaylistsFile $_.id
                    $plCnt = 0
                    if (Test-Path $plf) {
                        try { $plCnt = @(([System.IO.File]::ReadAllText($plf, [System.Text.Encoding]::UTF8) | ConvertFrom-Json)).Count } catch {}
                    }
                    [pscustomobject]@{ id = $_.id; name = $_.name; pin = $_.pin; playlistCount = $plCnt }
                })
                $out = @{ ok = $true; users = $users } | ConvertTo-Json -Depth 4 -Compress
                Send-Text $resp $out "application/json" 200
                continue
            }
            if ($req.HttpMethod -eq "POST") {
                $reader = New-Object System.IO.StreamReader($req.InputStream, [System.Text.Encoding]::UTF8)
                $body = $reader.ReadToEnd()
                $reader.Close()
                $payload = $body | ConvertFrom-Json
                $users = [System.Collections.ArrayList]@(Get-PersonalUsers)

                if ($payload.op -eq "create") {
                    $uName = ($payload.name ?? "").Trim()
                    $uPin  = ($payload.pin ?? "").Trim()
                    if ([string]::IsNullOrWhiteSpace($uName) -or $uPin.Length -lt 4) {
                        Send-Text $resp '{"ok":false,"error":"Nombre y PIN (mínimo 4 caracteres) requeridos"}' "application/json" 400
                        continue
                    }
                    if ($uPin -eq $expectedPin -or ($users | Where-Object { $_.pin -eq $uPin })) {
                        Send-Text $resp '{"ok":false,"error":"Ese PIN ya está en uso"}' "application/json" 400
                        continue
                    }
                    $newId = "u_" + [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
                    [void]$users.Add([pscustomobject]@{ id = $newId; name = $uName; pin = $uPin; createdAt = (Get-Date).ToString("o") })
                    Save-PersonalUsers $users
                    Send-Text $resp '{"ok":true}' "application/json" 200
                    continue
                }
                if ($payload.op -eq "delete") {
                    $delId = [string]($payload.id ?? "")
                    $kept = @($users | Where-Object { $_.id -ne $delId })
                    Save-PersonalUsers $kept
                    Send-Text $resp '{"ok":true}' "application/json" 200
                    continue
                }
                Send-Text $resp '{"ok":false,"error":"Operación no válida"}' "application/json" 400
                continue
            }
        }

        if ($path -eq "/api/library" -and $req.HttpMethod -eq "GET") {
            $qRaw = $req.QueryString["q"]
            $offset = 0; [void][int]::TryParse($req.QueryString["offset"], [ref]$offset)
            $limit = 50; [void][int]::TryParse($req.QueryString["limit"], [ref]$limit)
            $dlRoot = Join-Path ([Environment]::GetFolderPath("MyMusic")) "RadioPatiperro"
            [RadioLibraryIndex]::EnsureLoadedWithExtras($catalogFile, $dlRoot)
            if (Test-Path $statsFile) {
                try {
                    $rawS = [System.IO.File]::ReadAllText($statsFile, [System.Text.Encoding]::UTF8)
                    $objS = $rawS | ConvertFrom-Json
                    $spList = New-Object System.Collections.Generic.List[string]
                    $scList = New-Object System.Collections.Generic.List[int]
                    foreach ($prop in $objS.PSObject.Properties) {
                        $cnt = [int]($prop.Value.count ?? 0)
                        if ($cnt -gt 0) {
                            [void]$spList.Add([string]$prop.Name)
                            [void]$scList.Add($cnt)
                        }
                    }
                    if ($spList.Count -gt 0) {
                        [RadioLibraryIndex]::SetPlayCounts($spList.ToArray(), $scList.ToArray())
                    }
                } catch {}
            }
            $out = [RadioLibraryIndex]::SearchJson($catalogFile, $dlRoot, $qRaw, $offset, $limit)
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/yt_search" -and $req.HttpMethod -eq "GET") {
            $qRaw = ($req.QueryString["q"] ?? "").Trim()
            if ([string]::IsNullOrWhiteSpace($qRaw)) {
                Send-Text $resp '{"ok":true,"items":[]}' "application/json" 200
                continue
            }

            $ytdlp = Join-Path (Split-Path $PSScriptRoot -Parent) "tools\downloader\yt-dlp.exe"
            if (!(Test-Path $ytdlp)) { $ytdlp = "C:\Users\DZL\.gemini\antigravity\scratch\YouTubeDownloaderPRO\yt-dlp.exe" }
            if (!(Test-Path $ytdlp)) { $ytdlp = "C:\Users\DZL\.gemini\antigravity\scratch\RadioPatiperro_Paquete\tools\downloader\yt-dlp.exe" }
            if (!(Test-Path $ytdlp)) {
                Send-Text $resp '{"ok":false,"error":"yt-dlp.exe no encontrado","items":[]}' "application/json" 200
                continue
            }

            $ytLimit = 20
            [void][int]::TryParse($req.QueryString["limit"], [ref]$ytLimit)
            if ($ytLimit -lt 5 -or $ytLimit -gt 60) { $ytLimit = 20 }

            $ytItems = @()
            try {
                $lines = & $ytdlp --flat-playlist --dump-json --no-warnings "ytsearch${ytLimit}:$qRaw" 2>$null
                foreach ($line in $lines) {
                    if ([string]::IsNullOrWhiteSpace($line)) { continue }
                    try {
                        $j = $line | ConvertFrom-Json
                        $rawTitle = ($j.title ?? "").Trim()
                        $rawChannel = ($j.channel ?? $j.uploader ?? "").Trim() -replace '\s*-\s*Topic$',''
                        $artist = $rawChannel
                        $title = $rawTitle
                        if ($rawTitle -match '^(.+?)\s+-\s+(.+)$') {
                            $artist = $matches[1].Trim()
                            $title = $matches[2].Trim()
                        }
                        # Clean junk tags from title
                        $title = ($title -replace '\s*[\(\[](Official|Video|Audio|Letra|Lyrics|HD|HQ|4K|En Vivo|Live)[^\)\]]*[\)\]]','').Trim()
                        # Keep ONLY first/primary artist (strip feat., ft., &, x, ,)
                        $artist = ($artist -split '\s+(?:feat\.?|ft\.?|featuring|con|with|&|x|vs\.?)\s+|,|/|;|\+|\(', 2, 'IgnoreCase')[0].Trim()
                        if ([string]::IsNullOrWhiteSpace($artist)) { $artist = "Varios" }
                        $localHit = [RadioLibraryIndex]::FindLocalMatch($catalogFile, $title, $artist)
                        $ytItems += [pscustomobject]@{
                            id           = $j.id
                            title        = $title
                            artist       = $artist
                            rawTitle     = $rawTitle
                            duration     = [int]($j.duration ?? 0)
                            alreadyLocal = ($null -ne $localHit)
                            localIndex   = if ($null -ne $localHit) { $localHit.i } else { -1 }
                            localPath    = if ($null -ne $localHit) { $localHit.p } else { "" }
                            localTitle   = if ($null -ne $localHit) { $localHit.t } else { "" }
                            localArtist  = if ($null -ne $localHit) { $localHit.a } else { "" }
                        }
                    } catch {}
                }
            } catch {}

            $out = @{ ok = $true; items = @($ytItems) } | ConvertTo-Json -Depth 4 -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/personal_playlists" -and $req.HttpMethod -eq "GET") {
            $targetPlFile = Get-UserPlaylistsFile $session.id
            if (Test-Path $targetPlFile) {
                $rawPl = [System.IO.File]::ReadAllText($targetPlFile, [System.Text.Encoding]::UTF8)
                if ([string]::IsNullOrWhiteSpace($rawPl)) { $rawPl = "[]" }
                Send-Text $resp "{`"ok`":true,`"playlists`":$rawPl}" "application/json" 200
            } else {
                Send-Text $resp '{"ok":true,"playlists":[]}' "application/json" 200
            }
            continue
        }

        if ($path -eq "/api/personal_playlists" -and $req.HttpMethod -eq "POST") {
            $reader = New-Object System.IO.StreamReader($req.InputStream, [System.Text.Encoding]::UTF8)
            $body = $reader.ReadToEnd()
            $reader.Close()
            if ([string]::IsNullOrWhiteSpace($body)) { $body = "[]" }
            if (!(Test-Path $appData)) { New-Item -ItemType Directory -Path $appData -Force | Out-Null }
            $targetPlFile = Get-UserPlaylistsFile $session.id
            [System.IO.File]::WriteAllText($targetPlFile, $body, [System.Text.Encoding]::UTF8)
            Send-Text $resp '{"ok":true}' "application/json" 200
            continue
        }

        if ($path -eq "/api/share_targets" -and $req.HttpMethod -eq "GET") {
            $targets = New-Object System.Collections.ArrayList
            if ($session.id -ne "admin") {
                [void]$targets.Add([pscustomobject]@{ id = "admin"; name = "Administrador" })
            }
            foreach ($u in (Get-PersonalUsers)) {
                if ([string]$u.id -ne [string]$session.id) {
                    [void]$targets.Add([pscustomobject]@{ id = [string]$u.id; name = [string]$u.name })
                }
            }
            $out = @{ ok = $true; targets = @($targets) } | ConvertTo-Json -Depth 4 -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/shared_playlists" -and $req.HttpMethod -eq "GET") {
            $allShared = Get-SharedPlaylists
            $visible = @($allShared | Where-Object {
                $sw = @($_.shareWith)
                ([string]$_.ownerId -eq [string]$session.id) -or ($sw -contains "*") -or ($sw -contains [string]$session.id)
            })
            $out = @{ ok = $true; playlists = $visible } | ConvertTo-Json -Depth 6 -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/shared_playlists" -and $req.HttpMethod -eq "POST") {
            $reader = New-Object System.IO.StreamReader($req.InputStream, [System.Text.Encoding]::UTF8)
            $body = $reader.ReadToEnd()
            $reader.Close()
            try {
                $p = $body | ConvertFrom-Json
                $op = [string]($p.op ?? "publish")
                $allShared = [System.Collections.ArrayList]@(Get-SharedPlaylists)
                $plId = [string]($p.id ?? "")

                if ($op -eq "delete" -or $op -eq "unshare") {
                    $kept = @($allShared | Where-Object {
                        if ([string]$_.id -ne $plId) { return $true }
                        # Only owner or admin can remove
                        return -not (([string]$_.ownerId -eq [string]$session.id) -or ($session.role -eq "admin"))
                    })
                    Save-SharedPlaylists $kept
                    Send-Text $resp '{"ok":true}' "application/json" 200
                    continue
                }

                # op == "publish"
                $shareWith = @($p.shareWith | Where-Object { -not [string]::IsNullOrWhiteSpace([string]$_) } | ForEach-Object { [string]$_ })
                # Remove previous entry with same id owned by this user
                $kept = [System.Collections.ArrayList]@($allShared | Where-Object {
                    -not (([string]$_.id -eq $plId) -and (([string]$_.ownerId -eq [string]$session.id) -or ($session.role -eq "admin")))
                })
                if ($shareWith.Count -gt 0 -and -not [string]::IsNullOrWhiteSpace($plId)) {
                    $entry = [pscustomobject]@{
                        id        = $plId
                        name      = [string]($p.name ?? "Lista compartida")
                        tracks    = @($p.tracks)
                        ownerId   = [string]$session.id
                        ownerName = [string]$session.name
                        shareWith = $shareWith
                        updatedAt = (Get-Date).ToString("o")
                    }
                    [void]$kept.Insert(0, $entry)
                }
                Save-SharedPlaylists $kept
                Send-Text $resp '{"ok":true}' "application/json" 200
            } catch {
                Send-Text $resp '{"ok":false,"error":"Error guardando lista compartida"}' "application/json" 400
            }
            continue
        }

        if ($path -eq "/api/stats/play" -and $req.HttpMethod -eq "POST") {
            $reader = New-Object System.IO.StreamReader($req.InputStream, [System.Text.Encoding]::UTF8)
            $body = $reader.ReadToEnd()
            $reader.Close()
            try {
                $p = $body | ConvertFrom-Json
                $key = [string]($p.p ?? "")
                if (-not [string]::IsNullOrWhiteSpace($key)) {
                    $stats = @{}
                    if (Test-Path $statsFile) {
                        try {
                            $rawS = [System.IO.File]::ReadAllText($statsFile, [System.Text.Encoding]::UTF8)
                            $objS = $rawS | ConvertFrom-Json
                            foreach ($prop in $objS.PSObject.Properties) { $stats[$prop.Name] = $prop.Value }
                        } catch {}
                    }
                    $curCnt = if ($stats.ContainsKey($key) -and $stats[$key].count) { [int]$stats[$key].count } else { 0 }
                    $stats[$key] = @{
                        t          = [string]($p.t ?? "")
                        a          = [string]($p.a ?? "")
                        count      = $curCnt + 1
                        lastPlayed = (Get-Date).ToString("o")
                    }
                    if (!(Test-Path $appData)) { New-Item -ItemType Directory -Path $appData -Force | Out-Null }
                    [System.IO.File]::WriteAllText($statsFile, ($stats | ConvertTo-Json -Depth 4 -Compress), [System.Text.Encoding]::UTF8)
                }
            } catch {}
            Send-Text $resp '{"ok":true}' "application/json" 200
            continue
        }

        if ($path -eq "/api/stats" -and $req.HttpMethod -eq "GET") {
            # 1. Global Top 30 played tracks across ALL accounts
            $topPlayed = @()
            $totalPlays = 0
            if (Test-Path $statsFile) {
                try {
                    $rawS = [System.IO.File]::ReadAllText($statsFile, [System.Text.Encoding]::UTF8)
                    $objS = $rawS | ConvertFrom-Json
                    $listS = @()
                    foreach ($prop in $objS.PSObject.Properties) {
                        $cnt = [int]$prop.Value.count
                        $totalPlays += $cnt
                        $listS += [pscustomobject]@{
                            p     = [string]$prop.Name
                            t     = [string]$prop.Value.t
                            a     = [string]$prop.Value.a
                            count = $cnt
                        }
                    }
                    $topPlayed = @($listS | Sort-Object -Property count -Descending | Select-Object -First 30)
                } catch {}
            }

            # 2. Recent downloads (last 7 days) + Duplicate scan inside RadioPatiperro
            $musicRoot = Join-Path ([Environment]::GetFolderPath("MyMusic")) "RadioPatiperro"
            $recentDownloads = @()
            $dupFilesCount = 0
            $dupBytes = [int64]0
            $dupSamples = @()

            if (Test-Path $musicRoot) {
                $cutoff = (Get-Date).AddDays(-7)
                $allDl = Get-ChildItem -Path $musicRoot -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -match '\.(mp3|m4a|wav|flac|ogg)$' }
                $recentDownloads = @($allDl | Where-Object { $_.LastWriteTime -ge $cutoff } | Sort-Object LastWriteTime -Descending | Select-Object -First 30 | ForEach-Object {
                    [pscustomobject]@{
                        p      = $_.FullName
                        t      = $_.BaseName
                        artist = $_.Directory.Name
                        date   = $_.LastWriteTime.ToString("dd/MM HH:mm")
                    }
                })

                $seen = @{}
                foreach ($f in $allDl) {
                    $base = $f.BaseName
                    $dash = $base.IndexOf(" - ")
                    $tOnly = if ($dash -gt 0) { $base.Substring($dash + 3) } else { $base }
                    $norm = ($tOnly.ToLowerInvariant() -replace '\([^\)]*\)','' -replace '\[[^\]]*\]','' -replace '[^a-z0-9áéíóúñ]','').Replace('á','a').Replace('é','e').Replace('í','i').Replace('ó','o').Replace('ú','u').Replace('ñ','n')
                    if ($norm.Length -lt 5) { continue }
                    if ($seen.ContainsKey($norm)) {
                        $prev = $seen[$norm]
                        $dupFilesCount++
                        if ($f.Length -gt $prev.Length) {
                            $dupBytes += $prev.Length
                            $seen[$norm] = $f
                        } else {
                            $dupBytes += $f.Length
                        }
                        if ($dupSamples.Count -lt 25) { $dupSamples += ($f.Directory.Name + " / " + $f.Name) }
                    } else {
                        $seen[$norm] = $f
                    }
                }
            }

            $userCount = 1 + (Get-PersonalUsers).Count
            [RadioLibraryIndex]::EnsureLoadedWithExtras($catalogFile, $musicRoot)
            $catJson = [RadioLibraryIndex]::SearchJson($catalogFile, $musicRoot, "", 0, 1) | ConvertFrom-Json

            $out = @{
                ok              = $true
                role            = $session.role
                totalLibrary    = [int]($catJson.total ?? 0)
                totalPlays      = $totalPlays
                totalAccounts   = $userCount
                topPlayed       = $topPlayed
                recentDownloads = $recentDownloads
                duplicateCount  = $dupFilesCount
                duplicateMB     = [Math]::Round($dupBytes / 1MB, 1)
                duplicateSample = $dupSamples
            } | ConvertTo-Json -Depth 5 -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/stats/dedup" -and $req.HttpMethod -eq "POST") {
            if ($session.role -ne "admin") {
                Send-Text $resp '{"ok":false,"error":"Solo administrador"}' "application/json" 403
                continue
            }
            $musicRoot = Join-Path ([Environment]::GetFolderPath("MyMusic")) "RadioPatiperro"
            $deleted = 0
            $freedBytes = [int64]0
            if (Test-Path $musicRoot) {
                $allDl = Get-ChildItem -Path $musicRoot -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -match '\.(mp3|m4a|wav|flac|ogg)$' }
                $seen = @{}
                foreach ($f in $allDl) {
                    $base = $f.BaseName
                    $dash = $base.IndexOf(" - ")
                    $tOnly = if ($dash -gt 0) { $base.Substring($dash + 3) } else { $base }
                    $norm = ($tOnly.ToLowerInvariant() -replace '\([^\)]*\)','' -replace '\[[^\]]*\]','' -replace '[^a-z0-9áéíóúñ]','').Replace('á','a').Replace('é','e').Replace('í','i').Replace('ó','o').Replace('ú','u').Replace('ñ','n')
                    if ($norm.Length -lt 5) { continue }
                    if ($seen.ContainsKey($norm)) {
                        $prev = $seen[$norm]
                        try {
                            if ($f.Length -gt $prev.Length) {
                                $freedBytes += $prev.Length
                                Remove-Item -LiteralPath $prev.FullName -Force
                                $seen[$norm] = $f
                            } else {
                                $freedBytes += $f.Length
                                Remove-Item -LiteralPath $f.FullName -Force
                            }
                            $deleted++
                        } catch {}
                    } else {
                        $seen[$norm] = $f
                    }
                }
                # Clean empty folders
                Get-ChildItem -Path $musicRoot -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                    if ((Get-ChildItem -LiteralPath $_.FullName -Recurse -File -ErrorAction SilentlyContinue).Count -eq 0) {
                        Remove-Item -LiteralPath $_.FullName -Recurse -Force -ErrorAction SilentlyContinue
                    }
                }
            }
            $out = @{ ok = $true; deleted = $deleted; freedMB = [Math]::Round($freedBytes / 1MB, 1) } | ConvertTo-Json -Compress
            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/preview" -and $req.HttpMethod -eq "GET") {
            # CRITICAL FIX: Always prioritize exact file path 'p' (validated against catalog) over numeric 'idx'
            # so saved playlists NEVER play the wrong song after new downloads shift catalog indices!
            $filePath = ""
            $reqPath = $req.QueryString["p"]
            if (-not [string]::IsNullOrEmpty($reqPath)) {
                if ([RadioLibraryIndex]::IsAllowedPath($catalogFile, $reqPath)) {
                    $filePath = $reqPath
                }
            }
            if ([string]::IsNullOrEmpty($filePath)) {
                $idx = -1
                [void][int]::TryParse($req.QueryString["idx"], [ref]$idx)
                if ($idx -ge 0) {
                    $filePath = [RadioLibraryIndex]::GetPathByIndex($catalogFile, $idx)
                }
            }
            if ([string]::IsNullOrEmpty($filePath) -or !(Test-Path -LiteralPath $filePath)) {
                Send-Text $resp '{"ok":false,"error":"Archivo no disponible"}' "application/json" 404
                continue
            }
            if ($req.QueryString["download"] -eq "1") {
                $dlName = [System.IO.Path]::GetFileName($filePath) -replace '"',''
                $resp.Headers.Add("Content-Disposition", "attachment; filename=`"$dlName`"")
            }

            $ext = [System.IO.Path]::GetExtension($filePath).ToLowerInvariant()
            $mime = switch ($ext) {
                ".mp3"  { "audio/mpeg" }
                ".m4a"  { "audio/mp4" }
                ".ogg"  { "audio/ogg" }
                ".wav"  { "audio/wav" }
                ".flac" { "audio/flac" }
                default { "application/octet-stream" }
            }

            $fi = Get-Item -LiteralPath $filePath
            $totalLen = $fi.Length
            $rangeHdr = $req.Headers["Range"]
            $resp.Headers.Add("Accept-Ranges", "bytes")
            $resp.Headers.Add("Cache-Control", "no-store")
            $resp.ContentType = $mime

            $start = [int64]0
            $end = $totalLen - 1
            if ($rangeHdr -and $rangeHdr -match "bytes=(\d*)-(\d*)") {
                if ($matches[1]) { $start = [int64]$matches[1] }
                if ($matches[2]) { $end = [int64]$matches[2] }
                if ($end -ge $totalLen) { $end = $totalLen - 1 }
                $resp.StatusCode = 206
                $resp.Headers.Add("Content-Range", "bytes $start-$end/$totalLen")
            } else {
                $resp.StatusCode = 200
            }

            $chunkLen = $end - $start + 1
            $resp.ContentLength64 = $chunkLen
            $fs = [System.IO.File]::OpenRead($filePath)
            try {
                [void]$fs.Seek($start, [System.IO.SeekOrigin]::Begin)
                $buf = New-Object byte[] 65536
                $rem = $chunkLen
                while ($rem -gt 0) {
                    $toRead = [int][Math]::Min($buf.Length, $rem)
                    $read = $fs.Read($buf, 0, $toRead)
                    if ($read -le 0) { break }
                    $resp.OutputStream.Write($buf, 0, $read)
                    $rem -= $read
                }
            } finally {
                $fs.Close()
                $resp.OutputStream.Close()
            }
            continue
        }

        if ($path -eq "/api/state" -and $req.HttpMethod -eq "GET") {
            if ($session.role -ne "admin") {
                $outP = @{
                    ok       = $true
                    role     = "personal"
                    userId   = $session.id
                    userName = $session.name
                } | ConvertTo-Json -Compress
                Send-Text $resp $outP "application/json" 200
                continue
            }

            $stateObj = $null
            if (Test-Path $stateFile) {
                try { $stateObj = (Get-Content $stateFile -Raw -Encoding UTF8) | ConvertFrom-Json } catch {}
            }

            $chatMsgs = @()
            if (Test-Path $chatFile) {
                try {
                    $allChat = (Get-Content $chatFile -Raw -Encoding UTF8) | ConvertFrom-Json
                    if ($allChat) {
                        $chatMsgs = @($allChat | Select-Object -Last 25)
                    }
                } catch {}
            }

            $listeners = 0
            try {
                $ice = Invoke-RestMethod -Uri "http://127.0.0.1:8000/status-json.xsl" -TimeoutSec 2
                $src = $ice.icestats.source
                if ($src -is [System.Array]) { $src = $src[0] }
                if ($src -and $null -ne $src.listeners) { $listeners = [int]$src.listeners }
            } catch {}

            $out = @{
                ok        = $true
                role      = "admin"
                userId    = "admin"
                userName  = "Administrador"
                listeners = $listeners
                state     = $stateObj
                chat      = $chatMsgs
            } | ConvertTo-Json -Depth 8 -Compress

            Send-Text $resp $out "application/json" 200
            continue
        }

        if ($path -eq "/api/command" -and $req.HttpMethod -eq "POST") {
            $reader = New-Object System.IO.StreamReader($req.InputStream, [System.Text.Encoding]::UTF8)
            $body = $reader.ReadToEnd()
            $reader.Close()

            if ([string]::IsNullOrWhiteSpace($body)) {
                Send-Text $resp '{"ok":false,"error":"Cuerpo vacío"}' "application/json" 400
                continue
            }

            if ($session.role -ne "admin") {
                # Personal accounts can ONLY download missing YouTube songs to the PC (never touch live Radio!)
                try {
                    $parsedCmd = $body | ConvertFrom-Json
                    if ($parsedCmd.action -ne "download_youtube_track") {
                        Send-Text $resp '{"ok":false,"error":"Solo disponible para administrador"}' "application/json" 403
                        continue
                    }
                    $safeCmd = @{
                        action = "download_youtube_track"
                        params = @{
                            artist     = [string]($parsedCmd.params.artist ?? "Varios")
                            title      = [string]($parsedCmd.params.title ?? "")
                            videoId    = [string]($parsedCmd.params.videoId ?? "")
                            addToQueue = $false
                        }
                    } | ConvertTo-Json -Compress
                    $body = $safeCmd
                } catch {
                    Send-Text $resp '{"ok":false,"error":"Comando inválido"}' "application/json" 400
                    continue
                }
            }

            # Ensure AppData dir exists and write command atomically
            if (!(Test-Path $appData)) { New-Item -ItemType Directory -Path $appData -Force | Out-Null }
            [System.IO.File]::WriteAllText($cmdFile, $body, [System.Text.Encoding]::UTF8)
            Send-Text $resp '{"ok":true}' "application/json" 200
            continue
        }

        Send-Text $resp '{"ok":false,"error":"Not found"}' "application/json" 404
    } catch {
        try { $resp.StatusCode = 500; $resp.OutputStream.Close() } catch {}
    }
}
