![Screenshot of Ice2K.sys](screenie.png)
```

Ice2K/XP.sys
=================================

WHAT'S THIS?
A small desktop environment for GNU/Linux that looks like Windows 2000/XP.
It doesn't have it's own window manager right now (it uses IceWM).

The source code is kinda messy. I plan on rewriting a majority in C(++).
I might have forgotten to put some things here (the source tree is all
around my home folder... I'm trying to organize it)


INSTALLATION?
You should use a fresh Debian 13 installation. I have tested this with only
a fresh Debian 13 installation without any DE/WM installed.

It may work on other Debian-based distros but I haven't tested that.

Run the following:
    sudo apt-get install git ca-certificates
    git clone https://github.com/comdlg32/ice2k
    cd ice2k
    ./installer.sh
    cd ..
    startx

You can run most of the programs included from the source tree.
I'll make proper .desktop files for those soon.

I had to kind of rush this, expect bugs.

I am not responsible for any kind of damage to your computer. You should
probably not test this on your main computer for now, you can lose
data (unlikely. however you are most likely to lose dotfiles)

CHANGES IN THIS FORK (zwiebelchen/ice2k)
- Start menu like Windows 2000: vertical banner at the left
  (StartMenuBanner, "startbanner-server.png" or
  "startbanner-professional.png"), 32 px icons in the top level and 16 px
  in submenus (StartMenuIconSize) -- patched IceWM (ymenu.cc, wmprog.cc).
- After logon, a machine with the administrative tools (srvcfg) shows
  "Configure Your Server" to administrators like Windows 2000 Server did;
  everything else gets "Getting Started". The banner of "Shut Down Windows"
  and "Windows Security" follows the edition of the logon screen
  (edition= in /etc/lightdm/ice2k-logon.conf, default Server).
- The network icon next to the clock appears for every network card by
  itself; turn it off in the connection's properties
- Start menu and desktop icon captions follow the session language
  (menu.en/menu.de, lang/desktop-captions; switched at session start by
  ~/.icewm/programs/sessionlang/sessionlang). Add a language by adding
  menu.<lang> and a column in lang/desktop-captions.
- "Programs > Administrative Tools" ("Verwaltung") lists every .desktop
  file with the category X-Ice2k-AdminTools, e.g. the server tools from
  https://github.com/zwiebelchen/dnsmgr.
- Desktop: i2kdesk (shell/i2kdesk) replaces idesk. Icons can be selected
  like in Windows 2000 (click, Ctrl+click, rubber band; tinted icon,
  highlighted caption, focus rectangle), dragged, opened (double click,
  Enter), renamed in place (F2) and deleted (Del, files go to the trash).
  Long captions wrap (two lines, "..." when not selected). Right click on
  the desktop shows the original context menu (Active Desktop, Arrange
  Icons, Line Up Icons, Refresh, Paste, Paste Shortcut, New > Folder,
  Shortcut, Briefcase, Bitmap, WordPad, RTF, Text, Wave; Properties)
  instead of the start menu; right click on an icon shows Open, Empty
  Recycle Bin, Delete, Rename, Properties. Besides ~/.idesktop/*.lnk
  (idesk format, positions are written back) it shows the desktop folder
  (xdg-user-dir DESKTOP, else ~/Desktop). IceWM passes left/right clicks
  on the root window to it via _WIN_DESKTOP_BUTTON_PROXY (patched
  wmmgr.cc, UseRootButtons=2 in prefoverride).
- Network connection status (ncpastat): "Properties" opens "Local Area
  Connection Properties" (adapter, components, description) and from
  there "Internet Protocol (TCP/IP) Properties" with the Windows IP
  address control (obtain automatically / use the following address,
  gateway, DNS servers) and "Advanced" (several addresses and gateways,
  DNS server order, DNS suffix) -- control/ncpastat/lanprop.cpp. Applied
  with one i2ksudo call: ifupdown (/etc/network/interfaces[.d], dhcpcd
  block in /etc/dhcpcd.conf for own DNS servers with DHCP) or nmcli if
  NetworkManager manages the card. On a domain controller (ice2k-dcpromo)
  /etc/hosts is updated and samba-ad-dc restarted afterwards.
- "cmd" (Run dialog, Start > Programs > Accessories > Command Prompt):
  xterm like the Windows 2000 console -- 8x12 raster font (winvga-12),
  light grey on black, 80x25, title "C:\\WINNT\\system32\\cmd.exe", the
  original banner, prompt "C:\\Dokumente und Einstellungen\\<user>>",
  a blank line after each command and DOS aliases (dir, cls, copy, del,
  md, rd, ren, cd.., ver ...). "cmd /c" and "cmd /k" work too. The shell
  is still bash (cmd/cmd, cmd/cmdrc).
- Start > Search ("Suchen", also Win+F and the "Search" button in the
  explorer): i2ksearch (search/) -- the "Search Results" window of
  Windows 2000 with the Search bar (files or folders named, containing
  text, look in My Documents / Desktop / local drives / Browse...,
  Search Options: date, type, size, advanced) and the result list (Name,
  In Folder, Relevance, Size, Type, Modified; sortable; large/small
  icons, list, details). Also "Search for Computers" (hosts file, DNS),
  "Printers" (CUPS) and "On the Internet" (i2ksearch --computers/
  --printers/--internet).
- Start > Search > For People / the "People" link: "Find People" dialog
  of Windows 2000 (i2ksearch --people, search/people.cpp). Look in
  "Active Directory" (when /etc/samba/smb.conf has a realm) or "Local
  Users"; tabs "People" (name via ANR, e-mail, address, phone, other)
  and "Advanced" (field / condition / value); results with name, e-mail,
  business and home phone; "Properties" shows the address book summary.
  The directory is searched with LDAP and the Kerberos ticket of the
  logged-on user (ldapsearch -Y GSSAPI against the DC from "net ads
  info"; domain logons via PAM winbind leave it in /tmp/krb5cc_<uid>),
  i.e. with the user's own rights. Without a ticket it falls back to
  winbind (logon names only). Needs ldap-utils and
  libsasl2-modules-gssapi-mit.
- The Start button stays pressed while the start menu is open, like in
  Windows 2000 (patched ybutton.cc, flat look with image buttons).
- Quick Launch like Windows 2000 (patched IceWM, objbar.cc): the
  folder ~/.icewm/quicklaunch (.desktop shortcuts and other files) instead
  of the fixed toolbar; changes in the folder show up by themselves. Two
  grips (left of the icons and at the start of the task buttons) resize
  the area (saved in ~/.icewm/cfg/quicklaunch-width); icons that do not
  fit go into the "»" menu. Right click on an icon (also in "»"): the
  original menu -- Open, Send To (Desktop, My Documents, Mail Recipient),
  Cut, Copy, Paste, Create Shortcut, Delete, Rename, Properties; on the
  bar: Open Folder and the window commands. Dropping
  files, folders, programs or .desktop files from the explorer (XDND)
  creates a shortcut. Delete/Rename/Properties (General, Shortcut tabs)
  are the dialogs of i2kshortcut (shell/i2kshortcut). Existing homes get
  the prog entries of their ~/.icewm/toolbar once (sessionupdate), new
  ones the defaults Show Desktop, Internet Explorer, Outlook Express.
- Right click on an entry in Start > Programs (and its submenus): the menu
  of Windows 2000 like in Quick Launch, plus "Sort by Name" (patched IceWM:
  ymenu.cc, objmenu.cc, shellmenu.cc). Cut/Copy/Paste use the clipboard
  format of the explorer (Xfe). The menu files stay untouched; the changes
  of a user are kept in ~/.icewm/startmenu: shortcuts in Programs/<submenu>
  (own entries, folders become submenus; X-Ice2k-Replaces=<name> takes the
  place of an entry of the menu file), ".hidden" (deleted or replaced
  entries) and ".sorted" (menus sorted by name). Entries go by their
  displayed name, i.e. per language. Deleted entries come back by restoring
  them from the Recycle Bin; removing ~/.icewm/startmenu resets the menu.
- Task Manager (taskmgr/): "Windows Task Manager" of Windows 2000 with
  the tabs Applications (windows with a taskbar button: End Task, Switch
  To, New Task, right click menu, Windows menu: tile, cascade, minimize,
  maximize, bring to front, Go To Process; asks "End Now" if a program
  does not close within 5 s), Processes (from /proc: System Idle Process,
  System = kernel threads, all other processes; Select Columns..., sort
  by clicking a column header, End Process, End Process Tree, Set
  Priority, Set Affinity -- other users' processes via i2ksudo) and
  Performance (CPU and MEM meters, CPU history -- one graph or one per
  CPU, kernel times in red -- memory history, Totals, Physical Memory,
  Commit Charge, Kernel Memory), the status bar and the CPU meter in the
  tray. Options: Always On Top, Minimize On Use, Hide When Minimized;
  update speed High/Normal/Low/Paused; settings in ~/.foxrc/ice2k/taskmgr.
  German or English after $LANG. Opened by Ctrl+Alt+Del -> "Task
  Manager", by "Task Manager" in the taskbar's right click menu (patched
  IceWM wmtaskbar.cc, preference TaskManagerCommand, default "taskmgr")
  and by Ctrl+Shift+Esc (keys; existing homes get the line once via
  sessionupdate). A second start brings the running one to the front,
  also from the tray. Needs libxres-dev (process of windows without
  _NET_WM_PID). The texts are written after Windows 2000, not yet taken
  from taskmgr.exe.
- Ctrl+Alt+Del ("Windows Security", msgina/ctrlaltdel) in German when
  $LANG is German, "Logon Date" (session start from utmp) instead of the
  uptime, domain accounts shown as DOMAIN\user.
- Existing installations: ./update-startmenu.sh

MAIN AUTHORS
xcomposite (me)
https://johnconnection.neocities.org/ (https://github.com/johnconnection )
(he worked on some things, but I rewritten his code when I moved
majority of Ice2K.sys to FOX toolkit)

CREDITS
Thanks to enfaun and PixelOCDGuy for base of IceWM theme
Thanks to enfaun for GTK3 theme
Thanks to ohno for helping a bit out with my code
Thanks to zippy for testing
Thanks to the XFE project for the base of the file manager
Thanks to rozniak for porting XP/2K cursors
http://roland65.free.fr/xfe/
Thanks to nestoris for SE98 icon theme
Thanks to b00merang for linxp icon theme
Thanks to the FOX toolkit contributors for contributing to the FOX project,
some code of it is being used here, and it's the main GUI toolkit of this
project.
Thanks to https://github.com/travy-patty for logo and branding

Thanks to the developers of the IceWM project
Thanks to https://sillycycle.com/xlockmore.html for working on xlockmore
all these years
Thanks to Microsoft for their icons/assets/design

If I forgot to credit someone, let me know.

Any of my code that I haven't put a license file in is licensed in the
GPLv2.
```
