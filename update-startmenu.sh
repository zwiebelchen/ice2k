#!/bin/sh
# update-startmenu.sh -- bringt eine bestehende ice2k-Installation auf den
# Stand mit Windows-2000-Startmenü (Banner, große Symbole, Verwaltung,
# Sprache nach $LANG für Menü und Desktopsymbole) und Explorer mit
# Webansicht (linke Leiste wie beim Arbeitsplatz); "Erste Schritte" und
# "Ausführen" auf Deutsch, wenn $LANG deutsch ist.
#
# Aufruf als normaler Benutzer im ice2k-Quellbaum: ./update-startmenu.sh
# Baut und installiert IceWM, Xfe, i2kwelcome, runbox, i2ksearch, cmd, i2kdesk,
# i2kshortcut, msgina, taskmgr,
# i2ksudo und ncpastat neu und kopiert die neuen Dateien nach ~/.icewm und
# ~/.Xsession (icewm-dir/programs/sessionupdate); eigene Einstellungen
# (preferences, toolbar, keys ...) bleiben unangetastet. Liegt in /etc/skel
# eine ice2k-Vorlage (ice2k-logon), wird sie ebenfalls erneuert; andere
# Konten ziehen bei der nächsten Anmeldung nach. Danach ab- und wieder
# anmelden.

set -e
cd "$(dirname -- "$(readlink -f -- "$0")")"

if [ "$(id -u)" = 0 ]; then
	echo "Bitte als normaler Benutzer ausführen (sudo wird bei Bedarf gefragt)." >&2
	exit 1
fi

# "Personen suchen" (i2ksearch) fragt das Active Directory per LDAP mit
# dem Kerberos-Ticket des Benutzers ab; der Task-Manager (taskmgr) braucht
# libXRes, um die Prozesse älterer X-Programme zu finden
missing=""
for p in ldap-utils libsasl2-modules-gssapi-mit libxres-dev; do
	dpkg -s "$p" >/dev/null 2>&1 || missing="$missing $p"
done
if [ -n "$missing" ]; then
	echo "== Pakete nachinstallieren:$missing"
	sudo apt-get install -y --no-install-recommends $missing >/dev/null
fi

echo "== IceWM bauen und installieren"
(
	cd icewm-3.3.1
	# Neue Quelldateien stehen in Makefile.am; IceWMs make erzeugt die
	# Makefiles nicht selbst neu (maintainer mode). Darum nach einem
	# git pull mit geänderter Makefile.am automake und configure wiederholen.
	if [ ! -x configure ] || [ src/Makefile.am -nt src/Makefile.in ] || [ configure.ac -nt configure ]; then
		autoreconf -vif >/dev/null
		./configure >/dev/null
	fi
	[ -f Makefile ] || ./configure >/dev/null
	# Nur die Programme (src) bauen: die HTML-Doku braucht markdown oder
	# asciidoctor und hat sich nicht geändert.
	make -j"$(nproc)" -C src >/dev/null
	sudo make -C src install >/dev/null
	# Übersetzungen (z.B. "Task-Manager" im Kontextmenü der Taskleiste)
	make -C po >/dev/null
	sudo make -C po install >/dev/null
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

echo "== Erste Schritte, Ausführen, Suchen, Eingabeaufforderung, Desktop (i2kdesk), Strg+Alt+Entf und Task-Manager bauen und installieren"
for d in i2klibs/branding welcome rundlg search cmd shell/i2kdesk shell/i2kshortcut msgina taskmgr i2ksudo control/ncpastat shell/nettray shutdown logoff ice2kver; do
	(
		cd "$d"
		make clean >/dev/null
		make >/dev/null
		sudo make install >/dev/null
	)
done

sudo ldconfig

# Im Repo sind auch Build-Erzeugnisse eingecheckt (Makefiles, Programme).
# Nach dem Installieren auf den Stand im Repo zurücksetzen, damit das
# nächste "git pull" nicht an lokalen Änderungen scheitert.
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
	git checkout -- xfe-1.43.2 welcome rundlg msgina i2ksudo control/ncpastat shell/nettray shutdown logoff ice2kver i2klibs/branding icewm-3.3.1/po 2>/dev/null || true
fi

# Stand der Vorlage: "<Commit-Zeit> <Commit>" -- ice2k-session vergleicht
# die Zeit mit ~/.icewm/ice2k-stamp und aktualisiert ältere Homes.
stamp=$(git log -1 --format='%ct %h' 2>/dev/null || date +%s)

echo "== Dateien nach ~/.icewm"
sh icewm-dir/programs/sessionupdate/sessionupdate "$PWD/icewm-dir" "$PWD/.Xsession"
printf '%s\n' "$stamp" > ~/.icewm/ice2k-stamp

# Vorlage für neue Konten (ice2k-logon: /etc/skel) mitziehen -- sonst
# bekommen neue lokale und Domänenkonten den alten Stand.
if [ -d /etc/skel/.icewm ]; then
	echo "== Vorlage für neue Konten (/etc/skel)"
	sudo rm -rf /etc/skel/.icewm /etc/skel/.idesktop
	sudo cp -a icewm-dir /etc/skel/.icewm
	for f in .idesktop .ideskrc .foxrc .Xsession; do sudo cp -a "$f" /etc/skel/; done
	sudo chmod 755 /etc/skel/.Xsession
	printf '%s\n' "$stamp" | sudo tee /etc/skel/.icewm/ice2k-stamp >/dev/null
	sudo chown -R root:root /etc/skel/.icewm /etc/skel/.idesktop /etc/skel/.ideskrc /etc/skel/.foxrc /etc/skel/.Xsession
	echo "   Bestehende Konten werden bei ihrer nächsten Anmeldung aktualisiert (ice2k-session)."
fi

~/.icewm/programs/sessionlang/sessionlang
echo "Fertig. Bitte ab- und wieder anmelden."
echo "(Desktop sofort tauschen: killall idesk; i2kdesk &  -- das Kontextmenü"
echo " braucht aber das neue IceWM, also erst nach dem Neuanmelden.)"
