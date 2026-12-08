# Builds "Install PS Prompts.exe" from ps_prompts.py with PyInstaller.
# Usage: .\build_exe.ps1            (needs Python 3.12 on PATH)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$venv = Join-Path $here '.venv'
if (-not (Test-Path $venv)) { python -m venv $venv }
& "$venv\Scripts\python.exe" -m pip install --quiet pyinstaller==6.22.3
$work = Join-Path $here 'pyi'
& "$venv\Scripts\pyinstaller.exe" --onefile --console --noconfirm --clean `
    --name "Install PS Prompts" --paths $here `
    --distpath (Join-Path $here 'dist') --workpath $work --specpath $work `
    (Join-Path $here 'ps_prompts.py')
if ($LASTEXITCODE) { throw 'PyInstaller failed' }
"Built: $(Join-Path $here 'dist\Install PS Prompts.exe')"
