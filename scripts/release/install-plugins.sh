#!/usr/bin/env bash
# Shipped as install.sh inside the Linux suite archive.
set -eo pipefail
: "${HOME:?A home directory is required}"
cd -- "$(dirname -- "$0")"

labels=()
slugs=()
bundles=()
echo "Blood DSP plugins for $HOME"
while IFS=$'\t' read -r slug bundle label || [[ -n $slug ]]; do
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
seen_selected=()
has_selection=no
for key in "${selection[@]}"; do
  [[ -n $key ]] || continue
  has_selection=yes
  found=no
  for i in "${!slugs[@]}"; do
    if [[ $key == all || $key == "$((i+1))" || $key == "${slugs[i]}" ]]; then
      if [[ -z ${seen_selected[i]:-} ]]; then
        seen_selected[i]=1
        selected+=("$i")
      fi
      found=yes
    fi
  done
  if [[ $found == no ]]; then echo "Unknown plugin $key" >&2; exit 1; fi
done
if [[ $has_selection == no ]]; then
  for i in "${!slugs[@]}"; do
    selected+=("$i")
  done
fi

raw_formats=()
for f in "${formats[@]}"; do
  [[ -n $f ]] || continue
  raw_formats+=("$f")
done
formats=()
if [[ ${#raw_formats[@]} -eq 0 ]]; then
  formats=(clap vst3 lv2)
elif [[ ${#raw_formats[@]} -eq 1 && ${raw_formats[0]} == none ]]; then
  formats=()
else
  for format in "${raw_formats[@]}"; do
    case "$format" in
      all)
        for f in clap vst3 lv2; do
          case " ${formats[*]} " in
            *" $f "*) ;;
            *) formats+=("$f") ;;
          esac
        done
        ;;
      clap|vst3|lv2)
        case " ${formats[*]} " in
          *" $format "*) ;;
          *) formats+=("$format") ;;
        esac
        ;;
      *) echo "Unknown format $format" >&2; exit 1 ;;
    esac
  done
fi

installed=0
for i in "${selected[@]}"; do
  slug=${slugs[i]}
  bundle=${bundles[i]}
  for format in "${formats[@]}"; do
    mkdir -p "$HOME/.$format"
    rm -rf "$HOME/.$format/$bundle.$format"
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
    while IFS= read -r line || [[ -n $line ]]; do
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
