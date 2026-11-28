# run_demo.ps1 - the whole pipeline on Windows: build -> tests -> benchmark -> EVT -> figures.
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1                    # about 8 minutes
#   powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1 -LongSeconds 60    # quick version
#   ... -Python C:\path\to\python.exe     # an interpreter that has numpy, scipy and matplotlib
#   ... > results\run_log.txt 2>&1        # keep the console output next to the results
#
# Three open-loop runs against the same server:
#   dense  : a short run, every request kept (10k consecutive samples that hold only a few stalls)
#   sparse : the SAME rate for longer, 1 request in K kept (10k samples spread over many stalls).
#            The load equals the ground truth's; a lower rate would change the distribution,
#            because the backlog after each pause grows with the rate.
#   long   : the same rate for much longer, every request kept (the ground truth)
param(
    [int]$Rate = 2000,
    [int]$DenseSeconds = 5,         # 5 s * 2000 rps   = 10k samples
    [int]$SparseSeconds = 100,      # 100 s * 2000 rps = 200k requests, 1 in 20 kept = 10k samples
    [int]$SparseEvery = 20,
    [int]$LongSeconds = 300,        # 300 s * 2000 rps = 600k samples
    [int]$ClosedRequests = 30000,
    [string]$StallMode = "global",  # "request" = each request stalls with probability 1% (about 320 rps per connection)
    [int]$StallMinMs = 100,
    [int]$StallMaxMs = 500,
    [int]$GcIntervalMs = 2000,
    [int]$Port = 8080,
    [string]$OutDir = "results",
    [string]$Python = "python"
)
# No ErrorActionPreference=Stop: PowerShell 5.1 treats every stderr line of a native program
# (unittest prints there) as an error. Exit codes are checked explicitly instead.
Set-Location (Split-Path $PSScriptRoot -Parent)

function Step($name) { Write-Host "`n=== $name ===" -ForegroundColor Cyan }
function Check($what) { if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" } }

Step "build + unit tests"
$pyForMake = $Python -replace '\\', '/'
cmd /c "mingw32-make all test PYTHON=`"$pyForMake`" 2>&1"
Check "build/test"
if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Path $OutDir | Out-Null }

$srvArgs = "--port $Port --stall-mode $StallMode --stall-min-ms $StallMinMs --stall-max-ms $StallMaxMs --gc-interval-ms $GcIntervalMs"
$server = Start-Process -FilePath build\dummy_server.exe -ArgumentList $srvArgs -PassThru -NoNewWindow
Start-Sleep -Milliseconds 500
try {
    Step "closed-loop ($ClosedRequests requests)"
    build\closed_loop.exe --port $Port --requests $ClosedRequests --out $OutDir/closed
    Check "closed_loop"

    Step "open-loop DENSE sample ($Rate rps x $DenseSeconds s)"
    build\open_loop.exe --port $Port --rate $Rate --duration-s $DenseSeconds --warmup-s 1 --out $OutDir/open_dense --raw-out $OutDir/open_dense_raw.csv
    Check "open_loop (dense)"

    Step "open-loop SPARSE sample ($Rate rps x $SparseSeconds s, 1 in $SparseEvery kept)"
    build\open_loop.exe --port $Port --rate $Rate --duration-s $SparseSeconds --warmup-s 1 --out $OutDir/open_sparse --raw-out $OutDir/open_sparse_raw.csv --raw-every $SparseEvery
    Check "open_loop (sparse)"

    Step "open-loop LONG run / ground truth ($Rate rps x $LongSeconds s)"
    $rawMax = $Rate * $LongSeconds + 10000
    build\open_loop.exe --port $Port --rate $Rate --duration-s $LongSeconds --warmup-s 1 --out $OutDir/open_long --raw-out $OutDir/open_long_raw.csv --raw-max $rawMax
    Check "open_loop (long)"
}
finally {
    Stop-Process -Id $server.Id -Force
}

Step "EVT on the sparse sample"
& $Python analysis\evt_gpd.py $OutDir\open_sparse_raw.csv --sample-size 10000
Check "evt_gpd.py"

Step "validation figures"
$theory = @()
if ($StallMode -eq "global") { $theory = @("--theory", "$StallMinMs,$StallMaxMs,$GcIntervalMs") }
& $Python analysis\plot_validation.py --closed $OutDir\closed_buckets.csv --open $OutDir\open_long_buckets.csv `
    --dense-raw $OutDir\open_dense_raw.csv --sparse-raw $OutDir\open_sparse_raw.csv `
    --long-raw $OutDir\open_long_raw.csv --outdir $OutDir @theory
Check "plot_validation.py"
