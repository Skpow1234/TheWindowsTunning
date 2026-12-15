# WinTune bash completion (Phase 120)
# Source from ~/.bashrc:
#   source /path/to/WinTune/completions/wintune.bash

_wintune() {
  local cur prev
  COMPREPLY=()
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"

  local cmds="scan top tui doctor recommend report startup tasks updates blockers storage reliability memory maintenance apps boot services power apply rollback snooze history baseline diff retention service tray fleet commands version help"
  local flags="--help --version --verbose --debug --json --json-errors --compact-json --ndjson --no-color --no-unicode --safe-terminal --output --input --yes --dry-run --preview --plan --next --fail-on --via-service --log-file --theme --frames --schema-version --include-network --page --page-size --samples --interval --duration --limit --sort --watch --include-history --days"

  if [[ ${COMP_CWORD} -eq 1 ]]; then
    COMPREPLY=( $(compgen -W "${cmds}" -- "${cur}") )
    return 0
  fi

  case "${prev}" in
    --fail-on)
      COMPREPLY=( $(compgen -W "high critical" -- "${cur}") )
      return 0
      ;;
    --sort)
      COMPREPLY=( $(compgen -W "cpu memory disk network name" -- "${cur}") )
      return 0
      ;;
    --theme)
      COMPREPLY=( $(compgen -W "default compact mono high-contrast ssh" -- "${cur}") )
      return 0
      ;;
    --format|--schema-version)
      COMPREPLY=( $(compgen -W "1 2 text json" -- "${cur}") )
      return 0
      ;;
  esac

  if [[ "${cur}" == -* ]]; then
    COMPREPLY=( $(compgen -W "${flags}" -- "${cur}") )
    return 0
  fi
}

complete -F _wintune wintune wintune.exe
