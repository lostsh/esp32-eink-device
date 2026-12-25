#!/usr/bin/env bash
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
# Flashes the board from a machine with Nix, then deletes everything that was downloaded.
#
# During the session, caches and temporary files go to flash/.work.
# On exit, .work is deleted, along with the packages this session added
# to /nix/store (never those already present, nor those used elsewhere).
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$here/.work"
backups="$here/backups"
build="$here/../.pio/build/t5s3-pro"
flash_size=$((16 * 1024 * 1024))

die() { echo "Error: $*" >&2; exit 1; }

# --- Inside the nix-shell: the menu ----------------------------------------

find_port() {
  local p
  for p in /dev/serial/by-id/*Espressif* /dev/ttyACM* /dev/ttyUSB*; do
    [ -e "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

need_port() {
  port="$(find_port)" || {
    echo "Board not found. Plug it in, or put it in download mode:"
    echo "hold BOOT, press RST, release BOOT."
    return 1
  }
  [ -r "$port" ] && [ -w "$port" ] || {
    echo "No permission to use $port. In another terminal (valid until it is unplugged):"
    echo "  sudo chmod a+rw $(readlink -f "$port")"
    return 1
  }
  echo "Board: $port"
}

esp() { "$esptool" --chip esp32s3 --port "$port" "$@"; }

backup() {
  need_port || return 1
  mkdir -p "$backups"
  local out
  out="$backups/$(date +%Y%m%d-%H%M%S).bin"
  echo "Reading 16 MB, this takes a few minutes…"
  if esp read_flash 0 "$flash_size" "$work/backup.part" &&
    [ "$(stat -c %s "$work/backup.part")" -eq "$flash_size" ]; then
    mv "$work/backup.part" "$out" && echo "Backup: $out"
  else
    rm -f "$work/backup.part"
    echo "Backup failed."
    return 1
  fi
}

have_backup() { compgen -G "$backups/*.bin" >/dev/null; }

need_build() {
  [ -f "$build/$1" ] || { echo "Firmware missing: run 'pio run' first."; return 1; }
}

# Full image: bootloader, partitions and app. Erases the settings stored on the board.
install() {
  need_build firmware-merged.bin || return 1
  if ! have_backup; then
    local answer
    read -rp "No backup of the current firmware. Make one first? [Y/n] " answer || return 1
    case "$answer" in [nN]*) ;; *) backup || return 1 ;; esac
  fi
  need_port || return 1
  esp write_flash 0x0 "$build/firmware-merged.bin" && echo "Done. If the screen does not change, press RST."
}

# App only: assumes esp32-eink-device is already installed, and keeps the settings.
update() {
  need_build firmware.bin && need_port || return 1
  esp write_flash 0x10000 "$build/firmware.bin" && echo "Done. If the screen does not change, press RST."
}

restore() {
  have_backup || { echo "No backup in $backups."; return 1; }
  local file
  PS3="Backup to restore (anything else = cancel): "
  select file in "$backups"/*.bin; do break; done
  [ -n "${file:-}" ] || { echo "Cancelled."; return 1; }
  need_port || return 1
  esp write_flash 0x0 "$file" && echo "Restored. Press RST."
}

# Follows the board's messages, even if it restarts. Ctrl-C goes back to the menu.
logs() {
  need_port || return 1
  echo "Ctrl-C to go back to the menu."
  (
    trap 'exit 0' INT
    while :; do
      if port="$(find_port)" && stty -F "$port" 115200 raw -echo 2>/dev/null; then
        cat "$port" 2>/dev/null
      fi
      sleep 0.3
    done
  )
}

menu() {
  esptool="$(command -v esptool || command -v esptool.py)" || die "esptool is missing from the nix-shell."
  trap : INT # Ctrl-C interrupts the current action, not the session
  local choice
  while :; do
    printf '\n1) Back up the current firmware\n2) Install esp32-eink-device (first time)\n3) Update esp32-eink-device (keeps the settings)\n4) Show board messages\n5) Restore a backup\nq) Quit and clean up\n'
    read -rp "> " choice || return 0
    case "$choice" in
      1) backup ;;
      2) install ;;
      3) update ;;
      4) logs ;;
      5) restore ;;
      q | Q) return 0 ;;
    esac
  done
}

# --- Outside the nix-shell: preparation and cleanup -------------------------

store_paths() { find /nix/store -mindepth 1 -maxdepth 1 | LC_ALL=C sort; }

cleanup() {
  trap '' INT TERM HUP
  echo
  echo "Cleaning up… (do not interrupt)"
  local mine=() p left=0
  if [ -f "$work/evaluating" ]; then
    # Interrupted during evaluation: finish it to know which .drv files were already written.
    p="$(nix-instantiate "$here/shell.nix" -I "nixpkgs=$(cat "$work/evaluating")" 2>/dev/null)" &&
      echo "${p%%!*}" >>"$work/candidates"
  fi
  if [ -s "$work/candidates" ] && [ -f "$work/store-before" ]; then
    # Our paths = what the session uses, minus what existed before it.
    mapfile -t mine < <(
      while read -r p; do
        case "$p" in
          *.drv) nix-store --query --requisites --include-outputs "$p" 2>/dev/null ;;
          *) echo "$p" ;;
        esac
      done <"$work/candidates" | LC_ALL=C sort -u | LC_ALL=C comm -23 - "$work/store-before"
    )
  fi
  if [ ${#mine[@]} -gt 0 ] && ! nix-store --delete "${mine[@]}" >/dev/null 2>&1; then
    # A path used elsewhere blocks the whole batch: go through them one by one.
    local progress=1
    while [ $progress -eq 1 ]; do
      progress=0
      for p in "${mine[@]}"; do
        [ -e "$p" ] && nix-store --delete "$p" >/dev/null 2>&1 && progress=1
      done
    done
  fi
  for p in "${mine[@]}"; do [ -e "$p" ] && left=$((left + 1)); done
  echo "/nix/store: $((${#mine[@]} - left)) paths added by the session deleted."
  [ $left -gt 0 ] && echo "$left kept because they are used elsewhere ('nix-collect-garbage' will take them later)."
  if [ -f "$work/store-before" ] &&
    store_paths | LC_ALL=C comm -23 - "$work/store-before" | grep -qE '^/nix/store/tmp-|\.lock$'; then
    echo "Download interrupted: Nix left *.lock or tmp-* files in /nix/store, to be deleted with 'nix-collect-garbage'."
  fi
  rm -rf "$work"
  if have_backup; then echo "Backups kept in $backups"; fi
}

main() {
  command -v nix-shell >/dev/null || die "nix-shell not found."
  mkdir -p "$work/cache" "$work/tmp"
  # State left by a killed session is picked up again, so that its packages are cleaned up too.
  if [ ! -f "$work/store-before" ]; then
    store_paths >"$work/store-before.tmp" && mv "$work/store-before.tmp" "$work/store-before"
  fi
  trap cleanup EXIT
  trap 'exit 130' INT TERM HUP

  export XDG_CACHE_HOME="$work/cache" TMPDIR="$work/tmp"
  NIX_BUILD_SHELL="$(command -v bash)" # keeps nix-shell from downloading its own bash
  export NIX_BUILD_SHELL

  local nixpkgs drv
  nixpkgs="$(nix-instantiate --find-file nixpkgs 2>/dev/null)" ||
    nixpkgs="$(nix-instantiate --find-file nixpkgs \
      -I nixpkgs=https://github.com/NixOS/nixpkgs/archive/nixos-unstable.tar.gz)" ||
    die "nixpkgs not found."
  case "$nixpkgs" in /nix/store/*) echo "$nixpkgs" | cut -d/ -f1-4 >>"$work/candidates" ;; esac

  echo "$nixpkgs" >"$work/evaluating"
  drv="$(nix-instantiate "$here/shell.nix" -I "nixpkgs=$nixpkgs" 2>"$work/eval.log")" || {
    cat "$work/eval.log" >&2
    die "cannot evaluate shell.nix."
  }
  echo "${drv%%!*}" >>"$work/candidates"
  rm -f "$work/evaluating"

  nix-shell "$here/shell.nix" -I "nixpkgs=$nixpkgs" --run "bash $(printf %q "$here/flash.sh") --menu"
}

case "${1:-}" in
  --menu) menu ;;
  "") main ;;
  *) die "usage: ./flash.sh" ;;
esac
