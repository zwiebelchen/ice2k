#!/bin/sh
# update-startmenu.sh -- bringt eine bestehende ice2k-Installation auf den
# Stand mit Windows-2000-Startmenü (Banner, große Symbole, Verwaltung,
# Sprache nach $LANG für Menü und Desktopsymbole) und Explorer mit
# Webansicht (linke Leiste wie beim Arbeitsplatz).
#
# Aufruf als normaler Benutzer im ice2k-Quellbaum: ./update-startmenu.sh
# Baut und installiert IceWM und Xfe neu und kopiert die neuen Dateien nach
# ~/.icewm und ~/.Xsession; eigene Einstellungen (preferences, toolbar,
# keys ...) bleiben unangetastet. Danach ab- und wieder anmelden.

set -e
cd "$(dirname -- "$(readlink -f -- "$0")")"

if [ "$(id -u)" = 0 ]; then
	echo "Bitte als normaler Benutzer ausführen (sudo wird bei Bedarf gefragt)." >&2
	exit 1
fi

echo "== IceWM bauen und installieren"
(
	cd icewm-3.3.1
	[ -x configure ] || autoreconf -vif >/dev/null
	[ -f Makefile ] || ./configure >/dev/null
	# Nur die Programme (src) bauen: die HTML-Doku braucht markdown oder
	# asciidoctor und hat sich nicht geändert.
	make -j"$(nproc)" -C src >/dev/null
	sudo make -C src install >/dev/null
)

echo "== Xfe (Explorer) bauen und installieren"
(
	cd xfe-1.43.2
	[ -x configure ] || autoreconf -vif >/dev/null
	./configure >/dev/null
	make -j"$(nproc)" >/dev/null
	sudo make install >/dev/null
)

echo "== Dateien nach ~/.icewm"
mkdir -p ~/.icewm/programs ~/.icewm/icons
cp -f icewm-dir/menu.* icewm-dir/menu-top icewm-dir/prefoverride icewm-dir/startbanner-*.png ~/.icewm/
cp -f icewm-dir/icons/win2k-*.png ~/.icewm/icons/
cp -rf icewm-dir/lang ~/.icewm/
cp -rf icewm-dir/programs/sessionlang icewm-dir/programs/admintools ~/.icewm/programs/
cp -f .Xsession ~/.Xsession

~/.icewm/programs/sessionlang/sessionlang
echo "Fertig. Bitte ab- und wieder anmelden."
