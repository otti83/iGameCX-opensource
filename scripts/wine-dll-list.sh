
wine_dll_names() {
    wine_dll_root=$1; wine_dll_arch=$2; shift 2
    for wine_dll_list_name in "$@"; do
        [ -f "$wine_dll_root/config/$wine_dll_list_name.txt" ] || { echo "missing DLL list: config/$wine_dll_list_name.txt" >&2; return 1; }
    done
    for wine_dll_list_name in "$@"; do
        sed -e 's/#.*//' "$wine_dll_root/config/$wine_dll_list_name.txt"
    done | awk -v arch="$wine_dll_arch" 'NF && (NF < 2 || $2 == arch) && !seen[$1]++ { print $1 }'
}

wine_dll_leaf() {
    case "$1" in
        *.acm|*.ax|*.cpl|*.drv|*.ocx|*.tlb) echo "$1" ;;
        *) echo "$1.dll" ;;
    esac
}

wine_program_leaf() {
    case "$1" in
        *.*) echo "$1" ;;
        *) echo "$1.exe" ;;
    esac
}
