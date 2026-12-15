#!/bin/sh
# Source optional local workspace config (~/.config/ios27-redfin/env) without overriding explicit PF27/IOS27_PF.
# Guard against inheriting ios-redfin's iOS 16 PF/P (e.g. ~/.bashrc sourcing ~/.config/ios-redfin/env -> iOS_Pixel5).
_pf27_is_ios16() {
    case "$1" in
        *iOS_Pixel5*|*/ios-redfin-data|*/ios-redfin-data/*) return 0 ;;
        *) return 1 ;;
    esac
}
if [ -n "${PF:-}" ] && _pf27_is_ios16 "$PF"; then unset PF; fi
if [ -n "${P:-}" ] && _pf27_is_ios16 "$P"; then unset P; fi
if [ -n "${REDFIN_PF_ROOT:-}" ] && _pf27_is_ios16 "$REDFIN_PF_ROOT"; then unset REDFIN_PF_ROOT; fi

if [ -f "$HOME/.config/ios27-redfin/env" ]; then
    while IFS='=' read -r _k _v; do
        case "$_k" in ''|'#'*) continue;; esac
        _v=${_v%\"}; _v=${_v#\"}; _v=${_v%\'}; _v=${_v#\'}
        eval "if [ -z \"\${${_k}:-}\" ]; then ${_k}=\$_v; export ${_k}; fi"
    done < "$HOME/.config/ios27-redfin/env"
fi
# Explicit ios27 overrides take precedence
if [ -n "${PF27:-}" ] && [ -d "$PF27" ]; then PF="$PF27"; P="$PF27"; fi
if [ -n "${IOS27_PF:-}" ] && [ -d "$IOS27_PF" ]; then PF="$IOS27_PF"; P="$IOS27_PF"; fi
# Guard against caller scripts clobbering exported PF or P with a non-directory (e.g. PF=/var/local/..., P=$HOME/bin/pa27)
if [ -n "${PF:-}" ] && [ ! -d "$PF" ] && [ -n "${P:-}" ] && [ -d "$P" ]; then PF="$P"; fi
if [ -n "${P:-}" ] && [ ! -d "$P" ] && [ -n "${PF:-}" ] && [ -d "$PF" ]; then P="$PF"; fi
PF=${PF:-${P:-$HOME/ios27-redfin-data}}
P=${P:-$PF}
PF27=${PF27:-$PF}
export PF P PF27
