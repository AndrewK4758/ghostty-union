#include "ShellIntegrationScripts.h"

#include <QFileInfo>

namespace GhosttyUnionHistory {

GhosttyResourcesDetection detectGhosttyResources() {
    struct Candidate {
        const char *resources;
        const char *bin;
    };
    for (const Candidate &cand : {
             Candidate{"/usr/share/ghostty", "/usr/bin"},
             Candidate{"/Applications/Ghostty.app/Contents/Resources/ghostty",
                       "/Applications/Ghostty.app/Contents/MacOS"},
         }) {
        const QString resDir = QString::fromLatin1(cand.resources);
        if (QFileInfo(resDir).isDir()) {
            return {true, resDir, QString::fromLatin1(cand.bin)};
        }
    }
    return {};
}

QString detectGhosttyBashIntegrationPath() {
    for (const char *candidate : {
             "/usr/share/ghostty/shell-integration/bash/ghostty.bash",
             "/Applications/Ghostty.app/Contents/Resources/ghostty/shell-integration/bash/ghostty.bash",
         }) {
        const QString path = QString::fromLatin1(candidate);
        if (QFileInfo(path).isReadable()) {
            return path;
        }
    }
    return {};
}

QByteArray zshEnvWrapperScript() {
    static constexpr const char kZshEnvScript[] =
        "# ghostty-union per-pane Zsh wrapper (preserves Ghostty shell integration, user ZDOTDIR & opt-out)\n"
        "if [[ \"${GHOSTTY_UNION_NO_OSC133:-0}\" == \"1\" ]]; then\n"
        "    'builtin' 'unset' 'GHOSTTY_UNION_GHOSTTY_ZSHENV'\n"
        "    if [[ -n \"${GHOSTTY_ZSH_ZDOTDIR+X}\" ]]; then\n"
        "        'builtin' 'export' ZDOTDIR=\"$GHOSTTY_ZSH_ZDOTDIR\"\n"
        "        'builtin' 'unset' 'GHOSTTY_ZSH_ZDOTDIR'\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_ORIG_ZDOTDIR'\n"
        "    elif [[ -n \"${GHOSTTY_UNION_ORIG_ZDOTDIR+X}\" ]]; then\n"
        "        'builtin' 'export' ZDOTDIR=\"$GHOSTTY_UNION_ORIG_ZDOTDIR\"\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_ORIG_ZDOTDIR'\n"
        "    else\n"
        "        'builtin' 'unset' 'ZDOTDIR'\n"
        "    fi\n"
        "    {\n"
        "        'builtin' 'typeset' _gu_user_zshenv=${ZDOTDIR-$HOME}\"/.zshenv\"\n"
        "        [[ ! -r \"$_gu_user_zshenv\" ]] || 'builtin' 'source' '--' \"$_gu_user_zshenv\"\n"
        "    } always {\n"
        "        'builtin' 'unset' '_gu_user_zshenv'\n"
        "    }\n"
        "elif [[ -n \"${GHOSTTY_UNION_GHOSTTY_ZSHENV:-}\" && -r \"$GHOSTTY_UNION_GHOSTTY_ZSHENV\" ]]; then\n"
        "    'builtin' 'typeset' _gu_ghostty_env=\"$GHOSTTY_UNION_GHOSTTY_ZSHENV\"\n"
        "    'builtin' 'unset' 'GHOSTTY_UNION_GHOSTTY_ZSHENV'\n"
        "    'builtin' 'source' '--' \"$_gu_ghostty_env\"\n"
        "    'builtin' 'unset' '_gu_ghostty_env'\n"
        "else\n"
        "    'builtin' 'unset' 'GHOSTTY_UNION_GHOSTTY_ZSHENV'\n"
        "    if [[ -n \"${GHOSTTY_UNION_ORIG_ZDOTDIR+X}\" ]]; then\n"
        "        'builtin' 'export' ZDOTDIR=\"$GHOSTTY_UNION_ORIG_ZDOTDIR\"\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_ORIG_ZDOTDIR'\n"
        "    else\n"
        "        'builtin' 'unset' 'ZDOTDIR'\n"
        "    fi\n"
        "    {\n"
        "        'builtin' 'typeset' _gu_user_zshenv=${ZDOTDIR-$HOME}\"/.zshenv\"\n"
        "        [[ ! -r \"$_gu_user_zshenv\" ]] || 'builtin' 'source' '--' \"$_gu_user_zshenv\"\n"
        "    } always {\n"
        "        'builtin' 'unset' '_gu_user_zshenv'\n"
        "    }\n"
        "fi\n"
        "if [[ -o 'interactive' && -n \"${GHOSTTY_UNION_PANE_HISTFILE:-}\" ]]; then\n"
        "    _ghostty_union_pane_history_init() {\n"
        "        'builtin' 'local' _gu_hf=\"$GHOSTTY_UNION_PANE_HISTFILE\"\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_PANE_HISTFILE'\n"
        "        precmd_functions=(\"${precmd_functions[@]:#_ghostty_union_pane_history_init}\")\n"
        "        'builtin' 'unfunction' '--' '_ghostty_union_pane_history_init' 2>/dev/null\n"
        "        'builtin' 'unsetopt' 'SHARE_HISTORY' 2>/dev/null\n"
        "        'builtin' 'setopt' 'INC_APPEND_HISTORY' 'APPEND_HISTORY' 2>/dev/null\n"
        "        (( ${HISTSIZE:-0} < 1000 )) && 'builtin' 'typeset' '-gi' HISTSIZE=10000\n"
        "        (( ${SAVEHIST:-0} < 1000 )) && 'builtin' 'typeset' '-gi' SAVEHIST=10000\n"
        "        'builtin' 'fc' '-p' \"$_gu_hf\" \"$HISTSIZE\" \"$SAVEHIST\"\n"
        "    }\n"
        "    'builtin' 'typeset' '-ag' precmd_functions\n"
        "    precmd_functions+=(_ghostty_union_pane_history_init)\n"
        "fi\n"
        "if [[ -o 'interactive' && \"${GHOSTTY_UNION_NO_OSC133:-0}\" != \"1\" ]]; then\n"
        "    _gu_osc133_cmd_running=0\n"
        "    _ghostty_union_emit_133c() {\n"
        "        'builtin' 'emulate' '-L' 'zsh' '-o' 'no_warn_create_global' '-o' 'no_aliases' '-o' 'no_multibyte'\n"
        "        'builtin' 'local' 'LC_ALL=C'\n"
        "        'builtin' 'local' 'MATCH' 'MBEGIN' 'MEND'\n"
        "        'builtin' 'local' '-a' 'match' 'mbegin' 'mend'\n"
        "        'builtin' 'local' '_gu_fd'=\"${_ghostty_fd:-1}\"\n"
        "        'builtin' 'local' '_gu_cmd'=\"${1-}\"\n"
        "        if [[ -z \"$_gu_cmd\" || \"$_gu_cmd\" == [[:space:]]* || \"$_gu_cmd\" == *[[:cntrl:]]* ]] || (( ${#_gu_cmd} > 4096 )); then\n"
        "            'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e]133;C;cmdline_url=%20\\a'\n"
        "            return\n"
        "        fi\n"
        "        'builtin' 'setopt' 'nocasematch'\n"
        "        if [[ \"$_gu_cmd\" =~ '(^|[[:space:];|&(])(export[[:space:]]+|env[[:space:]]+|set[[:space:]]+|\\$((env|global|script|local|private):)?)?[A-Za-z0-9_.-]*(PASS|SECRET|TOKEN|API_KEY|PRIVATE_KEY|ACCESS_KEY|AUTH|CREDENTIAL|COOKIE)[A-Za-z0-9_.-]*[[:space:]]*=[[:space:]]*[^[:space:]]' \\\n"
        "           || \"$_gu_cmd\" =~ '(^|[[:space:];|&(])(curl|wget)[[:space:]](.*[[:space:]])?(-u|--user)([[:space:]]+[^[:space:]]|=[^[:space:]]|[^[:space:]])' \\\n"
        "           || \"$_gu_cmd\" =~ '(^|[^[:alnum:]_])(authorization[[:space:]]*:[[:space:]]*[^[:space:]]|bearer[[:space:]]+[^[:space:]])' \\\n"
        "           || \"$_gu_cmd\" =~ '(^|[[:space:];|&(])mysql(dump|admin|sh)?[[:space:]](.*[[:space:]])?(-p[^[:space:]]*|--password(=[^[:space:]]*|[[:space:]]+[^[:space:]]+)?)' \\\n"
        "           || \"$_gu_cmd\" =~ '(^|[[:space:];|&(])sshpass($|[^[:alnum:]_])' \\\n"
        "           || \"$_gu_cmd\" =~ '(^|[[:space:];|&(])sudo[[:space:]](.*[[:space:]])?-[A-Za-z]*S($|[^[:alnum:]_])' \\\n"
        "           || \"$_gu_cmd\" =~ '[A-Za-z][A-Za-z0-9+.-]*://[^[:space:]/@]*:[^[:space:]/@]+@' ]]; then\n"
        "            'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e]133;C;cmdline_url=%20\\a'\n"
        "            return\n"
        "        fi\n"
        "        'builtin' 'unsetopt' 'nocasematch'\n"
        "        if [[ \"$_gu_cmd\" =~ '(^|[^[:alnum:]_])Basic[[:space:]]+[A-Za-z0-9+/=]{4,}' \\\n"
        "           || \"$_gu_cmd\" =~ '-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----' \\\n"
        "           || \"$_gu_cmd\" =~ \"(^|[[:space:]\\\"'=:])(ghp_[A-Za-z0-9_]+|gho_[A-Za-z0-9_]+|github_pat_[A-Za-z0-9_]+|glpat-[A-Za-z0-9_-]+|sk-[A-Za-z0-9_-]{8,}|AKIA[0-9A-Z]{16}|xox[baprs]-[A-Za-z0-9-]+)\" ]]; then\n"
        "            'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e]133;C;cmdline_url=%20\\a'\n"
        "            return\n"
        "        fi\n"
        "        'builtin' 'local' '_gu_enc'=\"\" '_gu_c' '_gu_hex'\n"
        "        'builtin' 'integer' '_gu_i'=1 '_gu_len'=${#_gu_cmd}\n"
        "        while (( _gu_i <= _gu_len )); do\n"
        "            _gu_c=\"${_gu_cmd[_gu_i]}\"\n"
        "            if [[ \"$_gu_c\" == [A-Za-z0-9._~-] ]]; then\n"
        "                _gu_enc+=\"$_gu_c\"\n"
        "            else\n"
        "                'builtin' 'printf' '-v' '_gu_hex' '%%%02X' $(( #_gu_c ))\n"
        "                _gu_enc+=\"$_gu_hex\"\n"
        "            fi\n"
        "            (( ++_gu_i ))\n"
        "        done\n"
        "        'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e]133;C;cmdline_url='\"$_gu_enc\"$'\\a'\n"
        "    }\n"
        "    _ghostty_union_preexec() {\n"
        "        'builtin' 'emulate' '-L' 'zsh' '-o' 'no_warn_create_global' '-o' 'no_aliases'\n"
        "        'builtin' 'local' '_gu_fd'=\"${_ghostty_fd:-1}\"\n"
        "        if [[ -n ${_ghostty_saved_ps1+x} && \"$PS1\" == \"$_ghostty_marked_ps1\" ]]; then\n"
        "            PS1=$_ghostty_saved_ps1\n"
        "            PS2=$_ghostty_saved_ps2\n"
        "        fi\n"
        "        _ghostty_union_emit_133c \"$1\"\n"
        "        (( _ghostty_state = 1 ))\n"
        "        if [[ \"${GHOSTTY_SHELL_FEATURES:-}\" == *\"title\"* ]]; then\n"
        "            'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e]2;'\"${1//[[:cntrl:]]}\"$'\\a'\n"
        "        fi\n"
        "        if [[ \"${GHOSTTY_SHELL_FEATURES:-}\" == *\"cursor\"* ]]; then\n"
        "            'builtin' 'print' '-rnu' \"$_gu_fd\" -- $'\\e[0 q'\n"
        "        fi\n"
        "    }\n"
        "    _ghostty_union_complete_ghostty_handoff() {\n"
        "        'builtin' 'emulate' '-L' 'zsh' '-o' 'no_warn_create_global' '-o' 'no_aliases'\n"
        "        preexec_functions=(\"${preexec_functions[@]:#_ghostty_preexec}\")\n"
        "        preexec_functions=(\"${preexec_functions[@]:#_ghostty_union_osc133_preexec}\")\n"
        "        preexec_functions=(\"${preexec_functions[@]:#_ghostty_union_preexec}\" _ghostty_union_preexec)\n"
        "        precmd_functions=(\"${precmd_functions[@]:#_ghostty_union_osc133_precmd}\")\n"
        "    }\n"
        "    _ghostty_union_osc133_precmd() {\n"
        "        'builtin' 'local' _gu_ec=$?\n"
        "        'builtin' 'emulate' '-L' 'zsh' '-o' 'no_warn_create_global' '-o' 'no_aliases'\n"
        "        if (( ${+_ghostty_state} )); then\n"
        "            if (( ${+functions[_ghostty_deferred_init]} )); then\n"
        "                if [[ \"${functions[_ghostty_deferred_init]}\" != *\"_ghostty_union_complete_ghostty_handoff\"* ]]; then\n"
        "                    functions[_ghostty_deferred_init]+=$'\\n_ghostty_union_complete_ghostty_handoff'\n"
        "                fi\n"
        "                precmd_functions=(\"${precmd_functions[@]:#_ghostty_union_osc133_precmd}\" _ghostty_union_osc133_precmd)\n"
        "                return\n"
        "            fi\n"
        "            if (( ${precmd_functions[(Ie)_ghostty_deferred_init]} )); then\n"
        "                precmd_functions=(\"${precmd_functions[@]:#_ghostty_union_osc133_precmd}\" _ghostty_union_osc133_precmd)\n"
        "                return\n"
        "            fi\n"
        "            _ghostty_union_complete_ghostty_handoff\n"
        "            return\n"
        "        fi\n"
        "        if (( _gu_osc133_cmd_running )); then\n"
        "            'builtin' 'printf' '\\033]133;D;%s\\007' \"$_gu_ec\"\n"
        "            _gu_osc133_cmd_running=0\n"
        "        fi\n"
        "        'builtin' 'printf' '\\033]133;A\\007'\n"
        "        if [[ \"$PS1\" != *\"133;P;k=i\"* && \"$PS1\" != *\"133;A\"* ]]; then\n"
        "            PS1=$'%{\\e]133;P;k=i\\a%}'\"${PS1}\"\n"
        "        fi\n"
        "        if [[ \"$PS1\" != *\"133;B\"* ]]; then\n"
        "            PS1=\"${PS1}\"$'%{\\e]133;B\\a%}'\n"
        "        fi\n"
        "    }\n"
        "    _ghostty_union_osc133_preexec() {\n"
        "        (( ${+_ghostty_state} )) && return\n"
        "        _gu_osc133_cmd_running=1\n"
        "        _ghostty_union_emit_133c \"$1\"\n"
        "    }\n"
        "    'builtin' 'typeset' '-ag' precmd_functions preexec_functions\n"
        "    precmd_functions+=(_ghostty_union_osc133_precmd)\n"
        "    preexec_functions+=(_ghostty_union_osc133_preexec)\n"
        "fi\n";
    return QByteArray(kZshEnvScript);
}

QByteArray bashRcWrapperScript() {
    static constexpr const char kBashRcScript[] =
        "# ghostty-union per-pane Bash wrapper (Linux + macOS Bash 3.2/5.x compatible; zero DEBUG trap)\n"
        "if [[ -r /etc/bash.bashrc ]]; then\n"
        "    source /etc/bash.bashrc\n"
        "elif [[ -r /etc/bashrc ]]; then\n"
        "    source /etc/bashrc\n"
        "fi\n"
        "if [[ -r \"$HOME/.bashrc\" ]]; then\n"
        "    source \"$HOME/.bashrc\"\n"
        "fi\n"
        "if [[ -n \"${GHOSTTY_UNION_PANE_HISTFILE:-}\" ]]; then\n"
        "    export HISTFILE=\"$GHOSTTY_UNION_PANE_HISTFILE\"\n"
        "    unset GHOSTTY_UNION_PANE_HISTFILE\n"
        "    if [[ -z \"${HISTSIZE+x}\" || -z \"${HISTSIZE}\" ]]; then\n"
        "        HISTSIZE=10000\n"
        "    fi\n"
        "    if [[ -z \"${HISTFILESIZE+x}\" || -z \"${HISTFILESIZE}\" ]]; then\n"
        "        HISTFILESIZE=10000\n"
        "    fi\n"
        "    shopt -s histappend 2>/dev/null || true\n"
        "    builtin history -c\n"
        "    _ghostty_union_bash_hist_sync() {\n"
        "        local _gu_rc=$?\n"
        "        if (( BASH_VERSINFO[0] >= 4 )); then\n"
        "            builtin history -a \"$HISTFILE\" 2>/dev/null || true\n"
        "        elif [[ -n \"$(builtin history 1 2>/dev/null)\" ]]; then\n"
        "            builtin history -w \"$HISTFILE\" 2>/dev/null || true\n"
        "        fi\n"
        "        return \"$_gu_rc\"\n"
        "    }\n"
        "    if declare -p PROMPT_COMMAND 2>/dev/null | grep -q 'declare -a'; then\n"
        "        PROMPT_COMMAND+=(_ghostty_union_bash_hist_sync)\n"
        "    elif [[ -n \"${PROMPT_COMMAND:-}\" ]]; then\n"
        "        PROMPT_COMMAND=\"${PROMPT_COMMAND%;}; _ghostty_union_bash_hist_sync\"\n"
        "    else\n"
        "        PROMPT_COMMAND=\"_ghostty_union_bash_hist_sync\"\n"
        "    fi\n"
        "fi\n"
        "if [[ \"${GHOSTTY_UNION_NO_OSC133:-0}\" != \"1\" ]]; then\n"
        "    if [[ -z \"${_ghostty_executing+x}\" ]]; then\n"
        "        for _gu_gb in \"${GHOSTTY_RESOURCES_DIR:-/usr/share/ghostty}/shell-integration/bash/ghostty.bash\" \\\n"
        "            \"/Applications/Ghostty.app/Contents/Resources/ghostty/shell-integration/bash/ghostty.bash\"; do\n"
        "            if [[ -r \"$_gu_gb\" ]]; then\n"
        "                source \"$_gu_gb\"\n"
        "                break\n"
        "            fi\n"
        "        done\n"
        "        unset _gu_gb\n"
        "    fi\n"
        "    if [[ -z \"${_ghostty_executing+x}\" ]] && (( BASH_VERSINFO[0] > 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] >= 4) )); then\n"
        "        _gu_bash_osc133_armed=0\n"
        "        _ghostty_union_bash_osc133_prompt() {\n"
        "            local _gu_ec=$?\n"
        "            if [[ -n \"${_ghostty_executing+x}\" ]]; then return; fi\n"
        "            if (( _gu_bash_osc133_armed )); then\n"
        "                builtin printf '\\033]133;D;%s\\007' \"$_gu_ec\"\n"
        "            fi\n"
        "            _gu_bash_osc133_armed=1\n"
        "            builtin printf '\\033]133;A\\007'\n"
        "            if [[ \"$PS1\" != *\"133;P;k=i\"* && \"$PS1\" != *\"133;A\"* ]]; then\n"
        "                PS1=\"\\[\\e]133;P;k=i\\a\\]${PS1}\"\n"
        "            fi\n"
        "            if [[ \"$PS1\" != *\"133;B\"* ]]; then\n"
        "                PS1=\"${PS1}\\[\\e]133;B\\a\\]\"\n"
        "            fi\n"
        "            if [[ \"${PS0:-}\" != *\"133;C\"* ]]; then\n"
        "                PS0=\"${PS0:-}\\e]133;C\\a\"\n"
        "            fi\n"
        "        }\n"
        "        if declare -p PROMPT_COMMAND 2>/dev/null | grep -q 'declare -a'; then\n"
        "            PROMPT_COMMAND+=(_ghostty_union_bash_osc133_prompt)\n"
        "        elif [[ -n \"${PROMPT_COMMAND:-}\" ]]; then\n"
        "            PROMPT_COMMAND=\"${PROMPT_COMMAND%;}; _ghostty_union_bash_osc133_prompt\"\n"
        "        else\n"
        "            PROMPT_COMMAND=\"_ghostty_union_bash_osc133_prompt\"\n"
        "        fi\n"
        "    fi\n"
        "fi\n";
    return QByteArray(kBashRcScript);
}

QString powerShellInitScript(bool includeHistory, bool includeOsc133) {
    if (!includeHistory && !includeOsc133) {
        return {};
    }
    QString script;
    if (includeHistory) {
        script += QString::fromUtf8(R"ps($__gu_h = $env:GHOSTTY_UNION_PANE_HISTFILE
Remove-Item Env:GHOSTTY_UNION_PANE_HISTFILE -ErrorAction SilentlyContinue
if ($__gu_h) {
    try {
        if (-not (Get-Module PSReadLine)) { Import-Module PSReadLine -ErrorAction SilentlyContinue }
        if (Get-Command Set-PSReadLineOption -ErrorAction SilentlyContinue) {
            Set-PSReadLineOption -HistorySavePath $__gu_h -HistorySaveStyle SaveIncrementally
        }
    } catch { $null = $_ }
}
Remove-Variable __gu_h -ErrorAction SilentlyContinue
)ps");
    }
    if (includeOsc133) {
        script += QString::fromUtf8(R"ps(if ($env:GHOSTTY_UNION_NO_OSC133 -ne '1') {
    $global:__gu_osc133_ran = $false
    $global:__gu_osc133_clm = $false
    $global:__gu_orig_prompt = $function:prompt
    function global:prompt {
        $__gu_ok = $?
        $__gu_has_ec = Test-Path Variable:global:LASTEXITCODE
        $__gu_ec = if ($__gu_has_ec) { $global:LASTEXITCODE } else { $null }
        $__gu_e = [char]27
        $__gu_b = [char]7
        $__gu_out = ''
        if ($global:__gu_osc133_ran) {
            $__gu_code = if ($__gu_ok) { 0 } elseif ($null -ne $__gu_ec -and $__gu_ec -ne 0) { $__gu_ec } else { 1 }
            $__gu_out += "$__gu_e]133;D;$__gu_code$__gu_b"
            $global:__gu_osc133_ran = $false
        }
        $__gu_out += "$__gu_e]133;A$__gu_b"
        if ($global:__gu_orig_prompt) {
            if (-not $__gu_ok) { Write-Error '' -ErrorAction Ignore }
            $__gu_body = & $global:__gu_orig_prompt
        } else {
            $__gu_body = "PS $(Get-Location)> "
        }
        $__gu_text = if ($null -eq $__gu_body) { '' } else { ($__gu_body -join '') }
        if ($__gu_text -notlike '*133;B*') { $__gu_text += "$__gu_e]133;B$__gu_b" }
        if ($__gu_has_ec) { $global:LASTEXITCODE = $__gu_ec }
        return ($__gu_out + $__gu_text)
    }
    try {
        if (-not (Get-Module PSReadLine)) { Import-Module PSReadLine -ErrorAction SilentlyContinue }
    } catch { $null = $_ }
    if ($function:PSConsoleHostReadLine) {
        $global:__gu_orig_readline = $function:PSConsoleHostReadLine
        function global:PSConsoleHostReadLine {
            $__gu_line = & $global:__gu_orig_readline
            $__gu_e = [char]27
            $__gu_b = [char]7
            if ($null -ne $__gu_line -and $__gu_line.Length -gt 0) {
                $global:__gu_osc133_ran = $true
                if ($global:__gu_osc133_clm) {
                    Write-Host -NoNewline ("$__gu_e]133;C$__gu_b")
                } else {
                    try {
                        $__gu_safe = ($__gu_line -notmatch '^\s') -and
                            ($__gu_line -notmatch '[\x00-\x1F\x7F\u0080-\u009F\u2028\u2029]') -and
                            ([System.Text.Encoding]::UTF8.GetByteCount($__gu_line) -le 4096) -and
                            ($__gu_line -notmatch '(?i)(?:^|[\s;|&(])(?:export\s+|env\s+|set\s+|\$(?:(?:env|global|script|local|private):)?)?[A-Za-z0-9_.-]*(?:PASS|SECRET|TOKEN|API_KEY|PRIVATE_KEY|ACCESS_KEY|AUTH|CREDENTIAL|COOKIE)[A-Za-z0-9_.-]*\s*=\s*\S') -and
                            ($__gu_line -notmatch '(?i)(?:^|[\s;|&(])(?:curl|wget)\b.*\s(?:-u|--user)(?:\s+\S|=\S|\S)') -and
                            ($__gu_line -notmatch '(?i)(?:^|[\s;|&(])mysql(?:dump|admin|sh)?\b.*\s(?:-p\S*|--password(?:=\S*|\s+\S+)?)') -and
                            ($__gu_line -notmatch '(?i)(?:^|[\s;|&(])sudo\b.*\s-[A-Za-z]*S\b') -and
                            ($__gu_line -notmatch '(?i)\b(?:bearer\s+\S|authorization\s*:\s*\S|sshpass\b)') -and
                            ($__gu_line -cnotmatch '\bBasic\s+[A-Za-z0-9+/=]{4,}') -and
                            ($__gu_line -notmatch '[A-Za-z][A-Za-z0-9+.-]*://[^\s/@]*:[^\s/@]+@') -and
                            ($__gu_line -cnotmatch '-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----') -and
                            ($__gu_line -cnotmatch '(?:^|[\s"''=:])(?:ghp_[A-Za-z0-9_]+|gho_[A-Za-z0-9_]+|github_pat_[A-Za-z0-9_]+|glpat-[A-Za-z0-9_-]+|sk-[A-Za-z0-9_-]{8,}|AKIA[0-9A-Z]{16}|xox[baprs]-[A-Za-z0-9-]+)')
                        if ($__gu_safe) {
                            $__gu_enc = [System.Uri]::EscapeDataString($__gu_line)
                            [System.Console]::Write("$__gu_e]133;C;cmdline_url=$__gu_enc$__gu_b")
                        } else {
                            [System.Console]::Write("$__gu_e]133;C;cmdline_url=%20$__gu_b")
                        }
                    } catch {
                        $global:__gu_osc133_clm = $true
                        Write-Host -NoNewline ("$__gu_e]133;C$__gu_b")
                    }
                }
            }
            return $__gu_line
        }
    }
}
)ps");
    }
    return script;
}

QString encodePowerShellCommand(const QString &script) {
    QByteArray utf16le;
    utf16le.reserve(script.size() * 2);
    for (const QChar ch : script) {
        const char16_t u = ch.unicode();
        utf16le.append(static_cast<char>(u & 0xFF));
        utf16le.append(static_cast<char>((u >> 8) & 0xFF));
    }
    return QString::fromLatin1(utf16le.toBase64());
}

} // namespace GhosttyUnionHistory
