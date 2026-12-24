#!/bin/bash
# Installs or removes the DGX Spark fan module. Called by install.sh and uninstall.sh.
set -e

NAME=spark-ec-fan
MODULE=spark_ec_fan
KMOD_DIR="$(cd "$(dirname "$0")/../kmod" && pwd)"

remove_module() {
    local src
    modprobe -r "$MODULE" 2>/dev/null || true
    for src in /usr/src/"$NAME"-*; do
        [ -d "$src" ] || continue
        dkms remove "$NAME/${src#/usr/src/"$NAME"-}" --all || true
        rm -rf "$src"
    done
}

# The key DKMS signed the module with
signing_cert() {
    local cert
    for cert in /var/lib/shim-signed/mok/MOK.der /var/lib/dkms/mok.pub; do
        if [ -f "$cert" ]; then
            echo "$cert"
            return
        fi
    done
}

install_module() {
    local version src build kernel cert
    version=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"$/\1/p' "$KMOD_DIR/dkms.conf")
    src=/usr/src/$NAME-$version

    apt-get install -y dkms "linux-headers-$(uname -r)"
    remove_module
    mkdir -p "$src"
    cp "$KMOD_DIR"/{spark_ec_fan.c,Makefile,dkms.conf,COPYING} "$src/"
    dkms add "$NAME/$version"

    # For all installed kernels, a newer one may be waiting for a reboot
    for build in /lib/modules/*/build; do
        kernel=$(basename "${build%/build}")
        if [ -d "$build" ]; then
            dkms install "$NAME/$version" -k "$kernel" || true
        fi
    done

    if modprobe "$MODULE"; then
        echo "Fan module loaded."
        # nvfd gives up after a few starts without the module
        if systemctl is-failed --quiet nvfd.service; then
            systemctl daemon-reload
            systemctl reset-failed nvfd.service
            systemctl start nvfd.service || true
        else
            # It may be waiting for its next start
            systemctl reset-failed nvfd.service 2>/dev/null || true
        fi
        return
    fi

    dmesg 2>/dev/null | grep "$MODULE" | tail -n 3 || true
    cert=$(signing_cert)
    if mokutil --sb-state 2>/dev/null | grep -q 'SecureBoot enabled' &&
       ! mokutil --test-key "$cert" 2>/dev/null | grep -q 'already enrolled'; then
        cat << MSG

Secure Boot is on, so the module key has to be enrolled first:

  1. Run: sudo mokutil --import $cert
     and set a password. If it prints SKIP, use the one you set during the install
  2. Reboot with a monitor and keyboard connected
  3. Choose "Enroll MOK" on the blue screen and enter the password
MSG
    fi
    return 1
}

if [ "$EUID" -ne 0 ]; then
    echo "Please run this script with root privileges (sudo)"
    exit 1
fi

case "${1:-}" in
    install) install_module ;;
    remove)  remove_module ;;
    *)
        echo "Usage: sudo $(basename "$0") install|remove"
        exit 1
        ;;
esac
