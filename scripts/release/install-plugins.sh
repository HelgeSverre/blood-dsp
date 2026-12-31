#!/usr/bin/env bash
# Shipped as install.sh inside the Linux suite archive.
set -eo pipefail
: "${HOME:?A home directory is required}"
cd -- "$(dirname -- "$0")"

labels=()
slugs=()
bundles=()
echo "Blood DSP plugins for $HOME"
while IFS=$'\t' read -r slug bundle label; do
  slugs+=("$slug")
  bundles+=("$bundle")
  labels+=("$label")
  printf '%2d. %-36s %s\n' "${#slugs[@]}" "$label" "$slug"
done <plugins.tsv

IFS=', ' read -ra selection -p "Plugins by number or ID, separated by commas [all]: "
IFS=', ' read -ra formats -p "Formats (clap, vst3, lv2 or none) [all]: "
read -r -p "Install standalone apps where available? [y/N] " apps
case "$apps" in
  y|Y|yes) apps=yes ;;
  n|N|no|"") apps=no ;;
  *) echo "Expected y or n." >&2; exit 1 ;;
esac

# Resolve both lists before copying any files.
selected=()
for key in "${selection[@]:-all}"; do
  found=no
  for i in "${!slugs[@]}"; do
    if [[ $key == all || $key == "$((i+1))" || $key == "${slugs[i]}" ]]; then
      selected+=("$i")
      found=yes
    fi
  done
  if [[ $found == no ]]; then echo "Unknown plugin $key" >&2; exit 1; fi
done
if [[ ${formats[*]:-all} == all ]]; then formats=(clap vst3 lv2); fi
if [[ ${formats[*]} == none ]]; then formats=(); fi
for format in "${formats[@]}"; do
  case "$format" in
    clap|vst3|lv2) ;;
    *) echo "Unknown format $format" >&2; exit 1 ;;
  esac
done

installed=0
for i in "${selected[@]}"; do
  slug=${slugs[i]}
  bundle=${bundles[i]}
  for format in "${formats[@]}"; do
    mkdir -p "$HOME/.$format"
    cp -a "plugins/$bundle.$format" "$HOME/.$format/"
    echo "Installed ${labels[i]} ($format)"
    installed=1
  done
  exe="${bundle}_standalone"
  if [[ $apps == yes && -f plugins/$exe ]]; then
    bin="$HOME/.local/bin"
    share="$HOME/.local/share"
    mkdir -p "$bin" "$share/applications"
    cp -a "plugins/$exe" "$bin/"
    while IFS= read -r line; do
      if [[ $line == Exec=* ]]; then
        printf 'Exec="%s"\n' "$bin/$exe"
      else
        printf '%s\n' "$line"
      fi
    done <"plugins/desktop/$slug.desktop" >"$share/applications/$slug.desktop"
    for icon in plugins/desktop/hicolor/*/apps/"$slug.png"; do
      [[ -f $icon ]] || continue
      target="$share/icons/${icon#plugins/desktop/}"
      mkdir -p "$(dirname "$target")"
      cp "$icon" "$target"
    done
    echo "Installed ${labels[i]} (standalone)"
    installed=1
  fi
done
if [[ $installed == 0 ]]; then echo "No installable items selected." >&2; exit 1; fi
