_rubberhose_complete() {
    local current=${COMP_WORDS[COMP_CWORD]} options argument index
    local value= end_options=0
    COMPREPLY=()

    if (( COMP_CWORD == 1 )); then
        mapfile -t COMPREPLY < <(compgen -W 'create open close status help -h --help' -- "$current")
        return
    fi

    case ${COMP_WORDS[1]} in
        create) options='--force --stdin --gui --aspect-size --import -h --help' ;;
        open) options='--stdin --gui --no-mount -h --help' ;;
        close|status) options='-h --help' ;;
        *) return ;;
    esac

    for (( index = 2; index < COMP_CWORD; index++ )); do
        argument=${COMP_WORDS[index]}
        if [[ -n $value ]]; then
            value=
        elif (( end_options )); then
            return
        else
            case $argument in
                --) end_options=1 ;;
                --aspect-size) value=size ;;
                --import) value=file ;;
                --force|--stdin|--gui|--no-mount) ;;
                *) return ;;
            esac
        fi
    done

    if [[ $value == size ]]; then
        return
    elif [[ -z $value && $current == -* ]] && (( ! end_options )); then
        mapfile -t COMPREPLY < <(compgen -W "$options" -- "$current")
    else
        compopt -o filenames
        mapfile -t COMPREPLY < <(compgen -f -- "$current")
    fi
}

complete -F _rubberhose_complete rubberhose
