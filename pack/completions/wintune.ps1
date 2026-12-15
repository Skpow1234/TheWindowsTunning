# WinTune PowerShell completion (Phase 120)
# Dot-source or register:
#   . .\pack\completions\wintune.ps1
#   Register-ArgumentCompleter -CommandName wintune -ScriptBlock $WinTuneCompleter

$script:WinTuneCommands = @(
    'scan', 'top', 'tui', 'doctor', 'recommend', 'report', 'startup', 'tasks',
    'updates', 'blockers', 'storage', 'reliability', 'memory', 'maintenance',
    'apps', 'boot', 'services', 'power', 'apply', 'rollback', 'snooze',
    'history', 'baseline', 'diff', 'retention', 'service', 'tray', 'fleet',
    'commands', 'version', 'help'
)

$script:WinTuneFlags = @(
    '--help', '--version', '--verbose', '--debug', '--json', '--json-errors',
    '--compact-json', '--ndjson', '--no-color', '--no-unicode', '--safe-terminal',
    '--output', '--input', '--yes', '--dry-run', '--preview', '--plan', '--next',
    '--fail-on', '--via-service', '--log-file', '--theme', '--frames',
    '--schema-version', '--include-network', '--page', '--page-size',
    '--samples', '--interval', '--duration', '--limit', '--sort', '--watch',
    '--include-history', '--days'
)

$WinTuneCompleter = {
    param($wordToComplete, $commandAst, $cursorPosition)
    $text = $commandAst.ToString()
    if ($text -match '^\s*\S+\s*$' -or $wordToComplete -eq '') {
        $script:WinTuneCommands | Where-Object { $_ -like "$wordToComplete*" } |
            ForEach-Object {
                [System.Management.Automation.CompletionResult]::new($_, $_, 'ParameterValue', $_)
            }
        return
    }
    if ($wordToComplete.StartsWith('-')) {
        $script:WinTuneFlags | Where-Object { $_ -like "$wordToComplete*" } |
            ForEach-Object {
                [System.Management.Automation.CompletionResult]::new($_, $_, 'ParameterName', $_)
            }
    }
}

Register-ArgumentCompleter -Native -CommandName wintune -ScriptBlock $WinTuneCompleter
