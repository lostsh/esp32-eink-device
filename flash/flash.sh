#!/usr/bin/env bash
# Flashe la carte depuis une machine avec Nix, puis efface tout ce qui a été téléchargé.
#
# Pendant la session, caches et fichiers temporaires vont dans flash/.work.
# En quittant, .work est supprimé, ainsi que les paquets que cette session a
# ajoutés à /nix/store (jamais ceux déjà présents, ni ceux utilisés ailleurs).
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$here/.work"
backups="$here/backups"
build="$here/../.pio/build/t5s3-pro"
flash_size=$((16 * 1024 * 1024))

die() { echo "Erreur : $*" >&2; exit 1; }

# --- Dans le nix-shell : le menu -------------------------------------------

find_port() {
  local p
  for p in /dev/serial/by-id/*Espressif* /dev/ttyACM* /dev/ttyUSB*; do
    [ -e "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

need_port() {
  port="$(find_port)" || {
    echo "Carte introuvable. Branche-la, ou passe-la en mode téléchargement :"
    echo "maintenir BOOT, appuyer sur RST, relâcher BOOT."
    return 1
  }
  [ -r "$port" ] && [ -w "$port" ] || {
    echo "Pas le droit d'utiliser $port. Dans un autre terminal (valable jusqu'au débranchement) :"
    echo "  sudo chmod a+rw $(readlink -f "$port")"
    return 1
  }
  echo "Carte : $port"
}

esp() { "$esptool" --chip esp32s3 --port "$port" "$@"; }

backup() {
  need_port || return 1
  mkdir -p "$backups"
  local out
  out="$backups/$(date +%Y%m%d-%H%M%S).bin"
  echo "Lecture des 16 Mo, cela prend quelques minutes…"
  if esp read_flash 0 "$flash_size" "$work/backup.part" &&
    [ "$(stat -c %s "$work/backup.part")" -eq "$flash_size" ]; then
    mv "$work/backup.part" "$out" && echo "Sauvegarde : $out"
  else
    rm -f "$work/backup.part"
    echo "Sauvegarde échouée."
    return 1
  fi
}

have_backup() { compgen -G "$backups/*.bin" >/dev/null; }

need_build() {
  [ -f "$build/$1" ] || { echo "Firmware absent : lance « pio run » dans le devcontainer."; return 1; }
}

# Image complète : amorçage, partitions et app. Efface les réglages enregistrés sur la carte.
install() {
  need_build firmware-merged.bin || return 1
  if ! have_backup; then
    local answer
    read -rp "Aucune sauvegarde du firmware actuel. La faire d'abord ? [O/n] " answer || return 1
    case "$answer" in [nN]*) ;; *) backup || return 1 ;; esac
  fi
  need_port || return 1
  esp write_flash 0x0 "$build/firmware-merged.bin" && echo "Terminé. Si l'écran ne change pas, appuie sur RST."
}

# App seule : suppose que esp32-eink-device est déjà installé, et garde les réglages.
update() {
  need_build firmware.bin && need_port || return 1
  esp write_flash 0x10000 "$build/firmware.bin" && echo "Terminé. Si l'écran ne change pas, appuie sur RST."
}

restore() {
  have_backup || { echo "Aucune sauvegarde dans $backups."; return 1; }
  local file
  PS3="Sauvegarde à restaurer (autre = annuler) : "
  select file in "$backups"/*.bin; do break; done
  [ -n "${file:-}" ] || { echo "Annulé."; return 1; }
  need_port || return 1
  esp write_flash 0x0 "$file" && echo "Restauré. Appuie sur RST."
}

# Suit les messages de la carte, même si elle redémarre. Ctrl-C ramène au menu.
logs() {
  need_port || return 1
  echo "Ctrl-C pour revenir au menu."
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
  esptool="$(command -v esptool || command -v esptool.py)" || die "esptool absent du nix-shell."
  trap : INT # Ctrl-C interrompt l'action en cours, pas la session
  local choice
  while :; do
    printf '\n1) Sauvegarder le firmware actuel\n2) Installer esp32-eink-device (première fois)\n3) Mettre à jour esp32-eink-device (garde les réglages)\n4) Voir les messages de la carte\n5) Restaurer une sauvegarde\nq) Quitter et nettoyer\n'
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

# --- Hors du nix-shell : préparation et nettoyage ---------------------------

store_paths() { find /nix/store -mindepth 1 -maxdepth 1 | LC_ALL=C sort; }

cleanup() {
  trap '' INT TERM HUP
  echo
  echo "Nettoyage… (ne pas interrompre)"
  local mine=() p left=0
  if [ -f "$work/evaluating" ]; then
    # Interrompu pendant l'évaluation : on la termine pour connaître les .drv déjà écrits.
    p="$(nix-instantiate "$here/shell.nix" -I "nixpkgs=$(cat "$work/evaluating")" 2>/dev/null)" &&
      echo "${p%%!*}" >>"$work/candidates"
  fi
  if [ -s "$work/candidates" ] && [ -f "$work/store-before" ]; then
    # Nos chemins = ce que la session utilise, moins ce qui existait avant elle.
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
    # Un chemin utilisé ailleurs bloque le lot entier : on reprend un par un.
    local progress=1
    while [ $progress -eq 1 ]; do
      progress=0
      for p in "${mine[@]}"; do
        [ -e "$p" ] && nix-store --delete "$p" >/dev/null 2>&1 && progress=1
      done
    done
  fi
  for p in "${mine[@]}"; do [ -e "$p" ] && left=$((left + 1)); done
  echo "/nix/store : $((${#mine[@]} - left)) chemins ajoutés par la session supprimés."
  [ $left -gt 0 ] && echo "$left conservés car utilisés ailleurs (« nix-collect-garbage » les prendra ensuite)."
  if [ -f "$work/store-before" ] &&
    store_paths | LC_ALL=C comm -23 - "$work/store-before" | grep -qE '^/nix/store/tmp-|\.lock$'; then
    echo "Téléchargement interrompu : Nix a laissé des fichiers *.lock ou tmp-* dans /nix/store, à effacer avec « nix-collect-garbage »."
  fi
  rm -rf "$work"
  if have_backup; then echo "Sauvegardes conservées dans $backups"; fi
}

main() {
  command -v nix-shell >/dev/null || die "nix-shell introuvable."
  mkdir -p "$work/cache" "$work/tmp"
  # Un état laissé par une session tuée est repris, pour que ses paquets soient aussi nettoyés.
  if [ ! -f "$work/store-before" ]; then
    store_paths >"$work/store-before.tmp" && mv "$work/store-before.tmp" "$work/store-before"
  fi
  trap cleanup EXIT
  trap 'exit 130' INT TERM HUP

  export XDG_CACHE_HOME="$work/cache" TMPDIR="$work/tmp"
  NIX_BUILD_SHELL="$(command -v bash)" # évite que nix-shell télécharge son propre bash
  export NIX_BUILD_SHELL

  local nixpkgs drv
  nixpkgs="$(nix-instantiate --find-file nixpkgs 2>/dev/null)" ||
    nixpkgs="$(nix-instantiate --find-file nixpkgs \
      -I nixpkgs=https://github.com/NixOS/nixpkgs/archive/nixos-unstable.tar.gz)" ||
    die "nixpkgs introuvable."
  case "$nixpkgs" in /nix/store/*) echo "$nixpkgs" | cut -d/ -f1-4 >>"$work/candidates" ;; esac

  echo "$nixpkgs" >"$work/evaluating"
  drv="$(nix-instantiate "$here/shell.nix" -I "nixpkgs=$nixpkgs" 2>"$work/eval.log")" || {
    cat "$work/eval.log" >&2
    die "évaluation de shell.nix impossible."
  }
  echo "${drv%%!*}" >>"$work/candidates"
  rm -f "$work/evaluating"

  nix-shell "$here/shell.nix" -I "nixpkgs=$nixpkgs" --run "bash $(printf %q "$here/flash.sh") --menu"
}

case "${1:-}" in
  --menu) menu ;;
  "") main ;;
  *) die "usage : ./flash.sh" ;;
esac
