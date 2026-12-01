#!/bin/sh
# Regenerates main/ui/fonts/*.c with lv_font_conv (npm install -g lv_font_conv; 1.5.3) and fontTools. Sources
# (THIRD_PARTY.md):
#   ROBOTO: Roboto 3.011 variable, Roboto-Regular.ttf (googlefonts/roboto-classic), OFL-1.1; static instances at
#           weight 400 and 500 are cut with fontTools varLib.instancer
#   FA: FontAwesome5-Solid+Brands+Regular.woff from lvgl/scripts/built_in_font, OFL-1.1 (font), CC BY 4.0 (icons)
set -e
: "${ROBOTO:?path to Roboto variable TTF}"
here=$(dirname "$0")
# DEJAVU: DejaVuSans.ttf from lvgl/scripts/built_in_font (Bitstream Vera licence), arrow U+2192 missing in Roboto
: "${DEJAVU:=$here/../managed_components/lvgl__lvgl/scripts/built_in_font/DejaVuSans.ttf}"
: "${FA:=$here/../managed_components/lvgl__lvgl/scripts/built_in_font/FontAwesome5-Solid+Brands+Regular.woff}"
out=$(realpath "$here/../main/ui/fonts")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

python3 -m fontTools.varLib.instancer -q -o "$tmp/Roboto-Regular.ttf" "$ROBOTO" wght=400 wdth=100 ital=0
python3 -m fontTools.varLib.instancer -q -o "$tmp/Roboto-Medium.ttf" "$ROBOTO" wght=500 wdth=100 ital=0
cp "$FA" "$tmp/FontAwesome5.woff"
cp "$DEJAVU" "$tmp/DejaVuSans.ttf"
cd "$tmp"

TEXT=0x20-0x7e,0xa0-0xff,0x2013,0x2022,0x2026
DIGITS=0x20,0x2d,0x2e,0x30-0x3a
# wifi, play, pause, stop, check, check-circle, warning, exclamation-circle, thermometer-half, clock, tint, cog,
# chevron-left/right, angle-left/right, sync, download, hourglass-half, times, info-circle, undo, flag-checkered,
# list, bell, plug, sliders, bolt
ICONS=0xf1eb,0xf04b,0xf04c,0xf04d,0xf00c,0xf058,0xf071,0xf06a,0xf2c9,0xf017,0xf043,0xf013,0xf053,0xf054,0xf104,0xf105,0xf021,0xf019,0xf252,0xf00d,0xf05a,0xf0e2,0xf11e,0xf03a,0xf0f3,0xf1e6,0xf1de,0xf0e7

gen() {
	name=$1 size=$2
	shift 2
	lv_font_conv --format lvgl --bpp 4 --no-compress --lv-include lvgl.h --lv-font-name "$name" --size "$size" \
		"$@" -o "$name.c" >/dev/null
	mv "$name.c" "$out/"
}

mkdir -p "$out"
gen font_display 48 --font Roboto-Medium.ttf -r $DIGITS
gen font_hero 34 --font Roboto-Medium.ttf -r 0x20-0x7e,0xb0
gen font_headline 26 --font Roboto-Medium.ttf -r $TEXT --font DejaVuSans.ttf -r 0x2192 --font FontAwesome5.woff -r $ICONS
gen font_title 20 --font Roboto-Medium.ttf -r $TEXT --font DejaVuSans.ttf -r 0x2192 --font FontAwesome5.woff -r $ICONS
gen font_body 18 --font Roboto-Regular.ttf -r $TEXT --font DejaVuSans.ttf -r 0x2192 --font FontAwesome5.woff -r $ICONS
gen font_label 16 --font Roboto-Medium.ttf -r $TEXT --font DejaVuSans.ttf -r 0x2192 --font FontAwesome5.woff -r $ICONS
gen font_small 13 --font Roboto-Medium.ttf -r $DIGITS
gen font_icon 36 --font FontAwesome5.woff -r $ICONS
