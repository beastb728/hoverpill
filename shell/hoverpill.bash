# Tells hoverpill when a slow command finishes. Source this from ~/.bashrc.
# Change how long "slow" is, in seconds, by setting HOVERPILL_SLOW.

__hoverpill_hist='\!'

__hoverpill_done() {
    local status=$? secs cmd=Command num=${__hoverpill_hist@P}
    if [[ -n ${__hoverpill_t-} ]]; then
        secs=$((SECONDS - __hoverpill_t))
        # 130 is Ctrl-C: you were there, no need to tell you
        if ((secs >= ${HOVERPILL_SLOW:-15} && status != 130)); then
            # unchanged number: not saved in history (a repeat, or it began with a space)
            if [[ $num != "${__hoverpill_num-}" ]]; then
                cmd=$(HISTTIMEFORMAT='' history 1)
                [[ $cmd =~ ^\ *[0-9]+\*?\ *(.*) ]] && cmd=${BASH_REMATCH[1]}
            fi
            case $cmd in
                # things you sit in, rather than wait for
                vi|vi\ *|vim*|nvim*|nano*|less*|more\ *|man\ *|ssh\ *|top|htop*|btop*|watch\ *) ;;
                tmux*|screen*|bash|zsh|fish|python|python3|ipython*|node|mysql*|psql*|sqlite3*) ;;
                gdb*|claude*|su|su\ *|sudo\ -i*|sudo\ su*|tail\ *-f*|journalctl*|git\ log*|git\ diff*) ;;
                *) (hoverpill --done "$status" "$secs" "$cmd" >/dev/null 2>&1 &) ;;
            esac
        fi
    fi
    unset __hoverpill_t
    __hoverpill_num=$num
    return $status
}

if [[ $- == *i* && -z ${__hoverpill_on-} ]]; then
    __hoverpill_on=1
    # PS0 is expanded just before each command runs; this notes the time and prints nothing
    PS0=${PS0-}'${PS0:$((__hoverpill_t=SECONDS,0)):0}'
    PROMPT_COMMAND="__hoverpill_done${PROMPT_COMMAND:+;$PROMPT_COMMAND}"
fi
