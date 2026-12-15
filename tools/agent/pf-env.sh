#!/bin/sh
# Source optional local workspace config (~/.config/ios27-redfin/env) without overriding env vars.
if [ -f "$HOME/.config/ios27-redfin/env" ]; then
    while IFS='=' read -r _k _v; do
        case "$_k" in ''|'#'*) continue;; esac
        _v=${_v%\"}; _v=${_v#\"}; _v=${_v%\'}; _v=${_v#\'}
        eval "if [ -z \"\${${_k}:-}\" ]; then ${_k}=\$_v; export ${_k}; fi"
    done < "$HOME/.config/ios27-redfin/env"
fi
# Guard against caller scripts clobbering exported PF or P with a non-directory (e.g. PF=/var/local/..., P=$HOME/bin/pa27)
if [ -n "${PF:-}" ] && [ ! -d "$PF" ] && [ -n "${P:-}" ] && [ -d "$P" ]; then PF="$P"; fi
if [ -n "${P:-}" ] && [ ! -d "$P" ] && [ -n "${PF:-}" ] && [ -d "$PF" ]; then P="$PF"; fi
PF=${PF:-${P:-$HOME/ios27-redfin-data}}
P=${P:-$PF}
export PF P
