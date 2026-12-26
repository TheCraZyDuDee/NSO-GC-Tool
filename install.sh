#!/bin/sh
set -eu

usage() {
    printf '%s\n' 'Usage: ./install.sh [--uninstall] [--prefix /absolute/path]' \
        'Install nso-gc for the current user. The default prefix is ~/.local.'
}

prefix=${HOME}/.local
uninstall=false
while [ "$#" -gt 0 ]; do
    case "$1" in
        --uninstall)
            uninstall=true
            shift
            ;;
        --prefix)
            if [ "$#" -lt 2 ]; then
                usage >&2
                exit 2
            fi
            prefix=$2
            shift 2
            ;;
        --help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            exit 2
            ;;
    esac
done

case "$prefix" in
    /*) ;;
    *) printf '%s\n' 'The install prefix must be an absolute path.' >&2; exit 2 ;;
esac

doc_dir=$prefix/share/doc/nso-gc
if [ "$uninstall" = true ]; then
    rm -f -- "$prefix/bin/nso-gc" "$doc_dir/README.md" "$doc_dir/LICENSE" \
        "$doc_dir/linux/70-nso-gc.rules" "$doc_dir/linux/70-nso-gc-uinput.rules" \
        "$doc_dir/linux/nso-gc.conf"
    for dir in "$doc_dir/linux" "$doc_dir"; do
        if [ -d "$dir" ]; then
            rmdir -- "$dir" 2>/dev/null || true
        fi
    done
    printf 'Removed the nso-gc installation under %s\n' "$prefix"
    exit 0
fi

source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir=$source_dir/build-user
cmake -S "$source_dir" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF -DCMAKE_INSTALL_BINDIR=bin -DCMAKE_INSTALL_DOCDIR=share/doc/nso-gc
cmake --build "$build_dir" --config Release --target nso-gc
DESTDIR= cmake --install "$build_dir" --config Release --prefix "$prefix"

if ! "$prefix/bin/nso-gc" --check-access; then
    printf 'Installed successfully. Device setup details are in %s/README.md\n' "$doc_dir"
fi

printf 'Run %s/bin/nso-gc\n' "$prefix"
case ":${PATH}:" in
    *:"$prefix/bin":*) ;;
    *) printf 'Add %s/bin to PATH to run nso-gc by name.\n' "$prefix" ;;
esac
