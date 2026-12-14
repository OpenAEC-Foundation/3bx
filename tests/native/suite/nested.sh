case "$1" in
direct) run_with_timeout 5 --isolate-temporaries true "$3" temporary "$4" "$5" ;;
inner)
    run_with_timeout 30 "$3" sleep "$4/child" &
    run_with_timeout 30 "$3" sleep "$4/parallel" &
    if [[ "$6" == windows ]]; then
        "$3" orphan "$4/orphan" || exit
    fi
    wait
    ;;
outer) run_with_timeout "$6" --isolate-temporaries true "$5" "$0" inner "$2" "$3" "$4" "$5" "$7" ;;
esac
