#!/bin/sh
# update-startmenu.sh -- bringt eine bestehende ice2k-Installation auf den
# Stand mit Windows-2000-Startmenü (Banner, große Symbole, Verwaltung,
# Sprache nach $LANG für Menü und Desktopsymbole) und Explorer mit
# Webansicht (linke Leiste wie beim Arbeitsplatz); "Erste Schritte" und
# "Ausführen" auf Deutsch, wenn $LANG deutsch ist.
#
# Aufruf als normaler Benutzer im ice2k-Quellbaum: ./update-startmenu.sh
# Baut und installiert IceWM, Xfe, i2kwelcome und runbox neu und kopiert die neuen Dateien nach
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
	# Die erzeugten Autotools-Dateien liegen im Repo. Nach git pull können
	# Makefile.am & Co. zufällig neuer sein; dann will make automake in der
	# Version des Repos aufrufen. Zeitstempel in der richtigen Reihenfolge
	# setzen, damit nichts neu erzeugt werden muss.
	touch -d '-4 min' configure.ac $(find . -name Makefile.am) $(find . -name '*.m4' ! -name aclocal.m4)
	touch -d '-3 min' aclocal.m4
	touch -d '-2 min' configure config.h.in $(find . -name Makefile.in)
	./configure >/dev/null
	make -j"$(nproc)" >/dev/null
	sudo make install >/dev/null
)

echo "== Erste Schritte, Ausführen, Eingabeaufforderung, Desktop (i2kdesk) und Strg+Alt+Entf bauen und installieren"
for d in welcome rundlg cmd shell/i2kdesk msgina i2ksudo; do
	(
		cd "$d"
		make clean >/dev/null
		make >/dev/null
		sudo make install >/dev/null
	)
done

# Im Repo sind auch Build-Erzeugnisse eingecheckt (Makefiles, Programme).
# Nach dem Installieren auf den Stand im Repo zurücksetzen, damit das
# nächste "git pull" nicht an lokalen Änderungen scheitert.
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
	git checkout -- xfe-1.43.2 welcome rundlg msgina i2ksudo 2>/dev/null || true
fi

echo "== Dateien nach ~/.icewm"
mkdir -p ~/.icewm/programs ~/.icewm/icons
cp -f icewm-dir/menu.* icewm-dir/menu-top icewm-dir/prefoverride icewm-dir/startbanner-*.png ~/.icewm/
cp -f icewm-dir/icons/win2k-*.png ~/.icewm/icons/
cp -rf icewm-dir/lang ~/.icewm/
cp -rf icewm-dir/programs/sessionlang icewm-dir/programs/admintools ~/.icewm/programs/
mkdir -p ~/.icewm/programs/explorer
cp -f icewm-dir/programs/explorer/desktopicons ~/.icewm/programs/explorer/
# Desktop: i2kdesk statt idesk starten (Symbole markierbar, Kontextmenü
# wie Windows 2000). Die alte Zeile in ~/.icewm/startup ersetzen.
if [ -f ~/.icewm/startup ] && grep -q 'idesk &' ~/.icewm/startup; then
	sed -i -e '/^read deskiconson < ~\/.icewm\/cfg\/desk\/deskiconson$/d' \
	       -e 's/^\[ "${deskiconson}x" != "0x" \] && idesk &$/i2kdesk \&/' ~/.icewm/startup
fi
# Fenstersymbol der Eingabeaufforderung (xterm -name cmd)
grep -q '^cmd.icon:' ~/.icewm/winoptions 2>/dev/null || printf 'cmd.icon: terminal\n' >> ~/.icewm/winoptions
cp -f .Xsession ~/.Xsession

~/.icewm/programs/sessionlang/sessionlang
echo "Fertig. Bitte ab- und wieder anmelden."
echo "(Desktop sofort tauschen: killall idesk; i2kdesk &  -- das Kontextmenü"
echo " braucht aber das neue IceWM, also erst nach dem Neuanmelden.)"
