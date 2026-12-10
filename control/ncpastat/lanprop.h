// lanprop.h -- "Eigenschaften von LAN-Verbindung" und
// "Eigenschaften von Internetprotokoll (TCP/IP)" wie bei Windows 2000.
#pragma once
#include <fx.h>

// Zeigt den Dialog für die Schnittstelle "ifname" modal. "trayCheck" ist
// das Häkchen "Symbol ... anzeigen" des Statusfensters (wird übernommen
// bzw. gesetzt), "lanIcon" das Symbol der Verbindung.
void showLanProperties(FXWindow* owner, const char* ifname, FXIcon* lanIcon, FXCheckButton* trayCheck);
