param([string]$Compiler = 'gcc')
# 使用独立工作目录，避免测试改写项目根目录中的真实成绩和回放。
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$testRunPath = Join-Path $PSScriptRoot 'run'
New-Item -ItemType Directory -Path $testRunPath -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $testRunPath 'maps') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $projectRoot 'maps\training.snake') -Destination (Join-Path $testRunPath 'maps\training.snake')
$testCases = @(
    @{Source='test_core.c'; Name='core'; Extra=@()},
    @{Source='test_food_safety.c'; Name='food_safety'; Extra=@()},
    @{Source='test_resources.c'; Name='resources'; Extra=@()},
    @{Source='test_timing.c'; Name='timing'; Extra=@('-Wno-unused-function')}
)
foreach ($case in $testCases) {
    $exePath = Join-Path $testRunPath ($case.Name + '.exe')
    $sourcePath = Join-Path $PSScriptRoot $case.Source
    $compileArgs = @('-std=c11','-Wall','-Wextra','-Werror','-pedantic','-finput-charset=UTF-8') + $case.Extra + @($sourcePath,'-o',$exePath)
    & $Compiler @compileArgs
    if ($LASTEXITCODE -ne 0) { throw "编译失败：$($case.Source)" }
    Push-Location $testRunPath
    try {
        & $exePath | Tee-Object -FilePath ($case.Name + '_results.txt')
        if ($LASTEXITCODE -ne 0) { throw "测试未通过：$($case.Name)" }
    } finally { Pop-Location }
}
Write-Host '全部测试通过。结果保存在 tests/run/；该目录不需要提交。'
